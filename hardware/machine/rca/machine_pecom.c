#include "pecom.h"
#include "cdp1802_dev.h"
#include "cdp1869_dev.h"
#include "audio/tone.h"
#include "gemu/console.h"
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/dev/space.h"
#include "gemu/dev/state.h"
#include "gemu/gemu_display.h"
#include "gemu/memory.h"
#include "gemu/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── The core machine ────────────────────────────────────────────────────────
 * board (pecom-board): RAM, the boot mirror, the I/O group, CAPS LOCK, the
 * beam (frame_cycle); cpu (cdp1802): the machine's executor at 220,000
 * machine cycles a second; vis (cdp1869); tone (with -soundhw pcspk): Q's
 * 250 Hz beeper.
 * The bus, "program": RAM bank 1 at $0000, under the ROM's boot mirror
 * until the first OUT 1; the ROM at $8000; at $C000 RAM bank 2 (Pecom 32)
 * or the second ROM (Pecom 64); the VIS's character RAM ($F400) and page
 * RAM ($F800).  The CPU reads and writes through pecom_mem_read/_write, the
 * same decode, for speed.  The board's "screen" is the VIS's 240x216
 * bitmap.
 *
 * GEMU goes a machine cycle at a time, the VIS's timing for the cycle
 * (non-display, EF1-EF4, the frame interrupt) before each.  Here
 * pecom_run_span() goes from one change of those to the next: they change
 * at a few places on the beam, and with the VIS's registers (OUT 3-7, after
 * which the CPU yields). */
typedef struct RcaPecomCore {
    GemuMachine   *machine;
    GemuDevice    *board, *cpu, *vis, *tone;
    GemuSpace     *bus;
    GemuMapping   *mirror, *mirror_drop;
    GemuScreen    *screen;
} RcaPecomCore;

#define PECOM_MCYCLE_HZ CDP1802_MCYCLES_PER_SEC
#define PECOM_TONE_HZ   250u

/* Where the VIS's timing changes on the beam (pecom_video_timing). */
#define PECOM_INT_CYCLE     ((2u * PECOM32_MCYCLES_PER_FRAME) / CDP1869_LINES_TOTAL)
#define PECOM_DISPLAY_CYCLE (CDP1869_DISPLAY_START * CDP1869_MCYCLES_PER_LINE)
#define PECOM_VBLANK_CYCLE  (CDP1869_DISPLAY_END * CDP1869_MCYCLES_PER_LINE)

/*
 * CDP1869 8-color palette: bits [2]=R, [1]=B, [0]=G.
 * Pecom 32 BASIC uses white background (bkg=7) with black text (color=0).
 */
static const uint32_t pecom_palette[8] = {
    0xFF000000UL, /* 0 = black   */
    0xFF00FF00UL, /* 1 = green   */
    0xFF0000FFUL, /* 2 = blue    */
    0xFF00FFFFUL, /* 3 = cyan    */
    0xFFFF0000UL, /* 4 = red     */
    0xFFFFFF00UL, /* 5 = yellow  */
    0xFFFF00FFUL, /* 6 = magenta */
    0xFFFFFFFFUL, /* 7 = white   */
};

static void pecom_maps_sync(RcaPecom32State *s);

static void pecom_cpu_panic(Cdp1802 *cpu, const char *reason, void *ud) {
    char state[256];
    gemu_device_describe(((RcaPecom32State *)ud)->core->cpu, state, sizeof(state));
    gemu_err("gemu-rca: %s at %04X\n%s\n", reason, (uint16_t)(cpu->R[cpu->P] - 1), state);
    gemu_exit(1);
}

/* ── Memory map ──────────────────────────────────────────────────────────── */

/* The decode: the CPU's, and the monitor's view. */
static uint8_t pecom_mem_read(uint16_t addr, void *ud) {
    RcaPecom32State *s = ud;

    /* RAM bank 1: 0x0000-0x7FFF, under the boot mirror */
    if (addr < 0x8000u)
        return s->boot_mirror && addr < 0x4000u ? s->rom[addr] : s->ram1[addr];

    /* ROM at 0x8000-0xBFFF */
    if (addr < 0xC000u)
        return s->rom[addr - 0x8000u];

    /* 0xC000-0xF3FF: ROM chip 2 (Pecom 64) or RAM bank 2 (Pecom 32) */
    if (addr < PECOM32_CRAM_BASE)
        return s->rom_size > PECOM32_ROM_SIZE ? s->rom[addr - 0x8000u] : s->ram2[addr - 0xC000u];

    /* VIS-1870 char RAM: 0xF400-0xF7FF */
    if (addr < PECOM32_PRAM_BASE)
        return cdp1869_char_read(s->vis, addr - PECOM32_CRAM_BASE);

    /* VIS-1870 page RAM: 0xF800-0xFFFF */
    return cdp1869_page_read(s->vis, addr - PECOM32_PRAM_BASE);
}

static void pecom_mem_write(uint16_t addr, uint8_t val, void *ud) {
    RcaPecom32State *s = ud;

    /* RAM bank 1; the ROM and its mirror: read-only */
    if (addr < 0x8000u) {
        if (!s->boot_mirror || addr >= 0x4000u) s->ram1[addr] = val;
        return;
    }
    if (addr < 0xC000u) return;

    /* 0xC000-0xF3FF: read-only ROM2 (Pecom 64) or writable RAM2 (Pecom 32) */
    if (addr < PECOM32_CRAM_BASE) {
        if (s->rom_size <= PECOM32_ROM_SIZE)
            s->ram2[addr - 0xC000u] = val;
        return;
    }

    /* VIS-1870 char RAM: 0xF400-0xF7FF */
    if (addr < PECOM32_PRAM_BASE) {
        cdp1869_char_write(s->vis, addr - PECOM32_CRAM_BASE, val);
        return;
    }

    /* VIS-1870 page RAM: 0xF800-0xFFFF */
    cdp1869_page_write(s->vis, addr - PECOM32_PRAM_BASE, val);
}

/* Monitor memory view: side-effect-free.  Character RAM reads through the
 * VIS-1870 latch the PCB bit, so that window is not inspectable; every other
 * region of pecom_mem_read() is a plain array lookup. */
static bool pecom_mon_read(void *ud, uint64_t addr, uint8_t *val) {
    if (addr > 0xffffu) return false;
    if (addr >= PECOM32_CRAM_BASE && addr < PECOM32_PRAM_BASE) return false;
    *val = pecom_mem_read((uint16_t)addr, ud);
    return true;
}

static bool pecom_mon_write(void *ud, uint64_t addr, uint8_t val) {
    RcaPecom32State *s = ud;
    if (addr > 0xffffu) return false;
    if (addr >= 0x8000u && addr < 0xC000u) return false;            /* ROM */
    if (s->boot_mirror && addr < 0x4000u) return false;             /* ROM mirror */
    if (addr >= 0xC000u && addr < PECOM32_CRAM_BASE &&
        s->rom_size > PECOM32_ROM_SIZE) return false;               /* Pecom 64 ROM 2 */
    pecom_mem_write((uint16_t)addr, val, s);
    return true;
}

static void pecom_mon_cpu_state(void *ud, char *buf, size_t len) {
    cdp1802_format_state(((const RcaPecom32State *)ud)->cpu, buf, len);
}

/* ── I/O ─────────────────────────────────────────────────────────────────── */

/*
 * Pecom 32 keyboard matrix layout (from bare.xml):
 * IN 3 uses R[X] & 0x3F as the row address.
 * Each row has two keys at bit 0 and bit 1 (active-high: 1 = pressed).
 * Shift/Ctrl/Caps are handled via EF pins, not the matrix bits.
 */
static const struct {
    const char *name;  /* SDL key name (same vocabulary as GemuActionDef.default_key) */
    uint8_t     row;   /* matrix row: IN 3 address & 0x3F */
    uint8_t     bit;   /* 0 or 1 within that row */
} pecom_keymap[] = {
    {"Return", 0x0A, 0}, {"Home",  0x0A, 1},
    {"End",    0x0B, 0},
    {"0",      0x0C, 0}, {"1",     0x0C, 1},
    {"2",      0x0D, 0}, {"3",     0x0D, 1},
    {"4",      0x0E, 0}, {"5",     0x0E, 1},
    {"6",      0x0F, 0}, {"7",     0x0F, 1},
    {"8",      0x10, 0}, {"9",     0x10, 1},
    {":",      0x11, 0}, {";",     0x11, 1},
    {",",      0x12, 0}, {"=",     0x12, 1},
    {".",      0x13, 0}, {"/",     0x13, 1},
    {"Space",  0x14, 0}, {"a",     0x14, 1},
    {"b",      0x15, 0}, {"c",     0x15, 1},
    {"d",      0x16, 0}, {"e",     0x16, 1},
    {"f",      0x17, 0}, {"g",     0x17, 1},
    {"h",      0x18, 0}, {"i",     0x18, 1},
    {"j",      0x19, 0}, {"k",     0x19, 1},
    {"l",      0x1A, 0}, {"m",     0x1A, 1},
    {"n",      0x1B, 0}, {"o",     0x1B, 1},
    {"p",      0x1C, 0}, {"q",     0x1C, 1},
    {"r",      0x1D, 0}, {"s",     0x1D, 1},
    {"t",      0x1E, 0}, {"u",     0x1E, 1},
    {"v",      0x1F, 0}, {"w",     0x1F, 1},
    {"x",      0x20, 0}, {"y",     0x20, 1},
    {"z",      0x21, 0}, {"Down",  0x21, 1},
    {"Left",   0x22, 0}, {"Right", 0x22, 1},
    {"Up",     0x23, 0},
};
#define PECOM_N_KEYS (sizeof(pecom_keymap) / sizeof(pecom_keymap[0]))

static uint8_t pecom_io_in(uint8_t port, void *ud) {
    RcaPecom32State *s = ud;

    if (s->iogroup == 0 && port == 3) {
        /* IN 3 in iogroup 0: matrix keyboard row read.
         * R[X] (the memory address register at IN time) selects the row
         * via the lower 6 bits.  Active-high: bit set = key pressed. */
        uint8_t row = (uint8_t)(s->cpu->R[s->cpu->X] & 0x3Fu);
        return s->keys[row];
    }
    return 0xFFu;
}

static void pecom_io_out(uint8_t port, uint8_t val, void *ud) {
    RcaPecom32State *s = ud;

    if (port == 1) {
        /* OUT 1: iogroup selector (bit 1 = 1 → iogroup 2 / VIS-1870) */
        s->iogroup = (val & 0x02u) ? 2 : 0;
        if (s->boot_mirror) {
            s->boot_mirror = false;
            pecom_maps_sync(s);
        }
        return;
    }

    /* Iogroup 0: no OUT ports used by the keyboard (matrix uses IN 3 address bus) */
    if (s->iogroup == 2 && port >= 3 && port <= 7) {
        cdp1869_out(s->vis, port, s->cpu->memory_addr, val);
        cdp1802_yield(s->cpu);                /* (the display may be off now) */
    }
}

static void pecom_q_out(uint8_t q, void *ud) {
    RcaPecom32State *s = ud;
    s->vis->q = q & 1u;
    rca_sound_gate(&s->snd, q != 0);
}

/* ── Per-frame video timing ──────────────────────────────────────────────── */

/* The VIS's signals for the machine cycle at frame_cycle on the beam. */
static void pecom_video_timing(RcaPecom32State *s, unsigned frame_cycle) {
    /* Map CPU frame cycle → VIS-1870 scan line */
    unsigned vis_line = frame_cycle / CDP1869_MCYCLES_PER_LINE;

    /* non_display: true during VBlank (lines 0-47 and 264-311) */
    bool nd = (vis_line < CDP1869_DISPLAY_START ||
               vis_line >= CDP1869_DISPLAY_END);
    s->vis->non_display = nd || s->vis->dispoff;

    /* EF1: open-drain shared between VIS-1870 display timing and CTRL key.
     * High only when NOT in active display AND CTRL is not pressed. */
    s->cpu->EF[0] = s->vis->non_display && !s->key_ctrl;

    /* EF2 = SHIFT key, active-low: 0 when pressed, 1 when released. */
    s->cpu->EF[1] = !s->key_shift;

    /* EF3 = CAPS LOCK (pol=rev): 1 = not locked, 0 = locked.
     * BN3 fires when EF3=1 (caps not active), routing to lowercase path. */
    s->cpu->EF[2] = !(s->typing ? s->typed_caps : s->caps_locked);

    /* EF4 = ESC key, active-low. */
    s->cpu->EF[3] = !s->key_esc;

    /* Single interrupt per frame at "line 2" (start of VBlank) */
    if (frame_cycle == PECOM_INT_CYCLE)
        cdp1802_request_irq(s->cpu);
}

/* The executor's run: from one change of the VIS's signals to the next. */
static unsigned pecom_run_span(RcaPecom32State *s, unsigned n) {
    unsigned done = 0;
    do {
        unsigned fc = (unsigned)s->frame_cycle;
        pecom_video_timing(s, fc);
        unsigned next = fc < PECOM_INT_CYCLE     ? PECOM_INT_CYCLE
                      : fc < PECOM_DISPLAY_CYCLE ? PECOM_DISPLAY_CYCLE
                      : fc < PECOM_VBLANK_CYCLE  ? PECOM_VBLANK_CYCLE : PECOM32_MCYCLES_PER_FRAME;
        unsigned k = next - fc;
        if (k > n - done) k = n - done;
        unsigned ran = cdp1802_run(s->cpu, k);
        done += ran;
        if ((s->frame_cycle += ran) >= PECOM32_MCYCLES_PER_FRAME) s->frame_cycle = 0;
    } while (done < n && !s->cpu->yield);
    return done;
}

/* With breakpoints, a machine cycle at a time, as GEMU's always goes, to
 * stop before an instruction at one. */
static unsigned pecom_run(void *ud, unsigned n) {
    RcaPecom32State *s = ud;
    if (!gemu_monitor_has_exec_breakpoints(s->monitor))
        return pecom_run_span(s, n);
    unsigned done = 0;
    while (done < n) {
        if (s->cpu->state == CDP1802_S_FETCH &&
            gemu_monitor_check_exec(s->monitor, s->cpu->R[s->cpu->P])) {
            gemu_machine_stop(s->core->machine);
            break;
        }
        done += pecom_run_span(s, 1);
    }
    return done;
}

/* The monitor's step: to the instruction's end (bounded, in case of IDL). */
static void pecom_step_instruction(RcaPecom32State *s) {
    uint32_t start = s->cpu->insn_count;
    for (int i = 0; i < 1024 && s->cpu->insn_count == start; i++)
        pecom_run_span(s, 1);
}

/* ── The board ───────────────────────────────────────────────────────────── */

static uint8_t vis_char_r(void *ud, uint32_t off) {
    return cdp1869_char_read(((RcaPecom32State *)ud)->vis, (uint16_t)off);
}
static void vis_char_w(void *ud, uint32_t off, uint8_t v) {
    cdp1869_char_write(((RcaPecom32State *)ud)->vis, (uint16_t)off, v);
}
static uint8_t vis_page_r(void *ud, uint32_t off) {
    return cdp1869_page_read(((RcaPecom32State *)ud)->vis, (uint16_t)off);
}
static void vis_page_w(void *ud, uint32_t off, uint8_t v) {
    cdp1869_page_write(((RcaPecom32State *)ud)->vis, (uint16_t)off, v);
}
static void drop_w(void *ud, uint32_t off, uint8_t v) { (void)ud; (void)off; (void)v; }
static const GemuHandlers vis_char_handlers = { .r8 = vis_char_r, .w8 = vis_char_w };
static const GemuHandlers vis_page_handlers = { .r8 = vis_page_r, .w8 = vis_page_w };
static const GemuHandlers drop_handlers     = { .w8 = drop_w };

/* The boot mirror, on until the first OUT 1. */
static void pecom_maps_sync(RcaPecom32State *s) {
    RcaPecomCore *c = s->core;
    if (!c || !c->mirror) return;
    gemu_mapping_enable(c->mirror, s->boot_mirror);
    gemu_mapping_enable(c->mirror_drop, s->boot_mirror);
}

static bool pecom_bus_build(RcaPecom32State *s) {
    RcaPecomCore *c = s->core;
    GemuSpace *b = c->bus = gemu_space_new(c->machine, "program", 16, 8, GEMU_BIG_ENDIAN);
    if (!b) return false;
    bool p64 = s->rom_size > PECOM32_ROM_SIZE;
    bool ok = gemu_space_map_ram(b, 0x0000, PECOM32_RAM1_SIZE, s->ram1, 0, 0) &&
              (c->mirror = gemu_space_map_ram(b, 0x0000, 0x4000, s->rom, GEMU_MAP_READONLY, 1)) != NULL &&
              (c->mirror_drop = gemu_space_map(b, 0x0000, 0x4000, &drop_handlers, s, 1, 0)) != NULL &&
              gemu_space_map_ram(b, 0x8000, 0x4000, s->rom, GEMU_MAP_READONLY, 0) &&
              (p64 ? gemu_space_map_ram(b, 0xC000, 0x3400, s->rom + 0x4000, GEMU_MAP_READONLY, 0)
                   : gemu_space_map_ram(b, 0xC000, 0x3400, s->ram2, 0, 0)) &&
              gemu_space_map(b, PECOM32_CRAM_BASE, 0x400, &vis_char_handlers, s, 0, 0) &&
              gemu_space_map(b, PECOM32_PRAM_BASE, 0x800, &vis_page_handlers, s, 0, 0);
    if (ok) pecom_maps_sync(s);
    return ok;
}

static void pecom_board_describe(GemuDevice *d, char *buf, size_t len) {
    const RcaPecom32State *s = *(RcaPecom32State **)d->priv;
    snprintf(buf, len, "Pecom %s; %s; I/O group %u; CAPS %s; frame cycle %lu of %u",
             s->rom_size > PECOM32_ROM_SIZE ? "64" : "32",
             s->boot_mirror ? "booting (ROM at $0000)" : "RAM at $0000", s->iogroup,
             s->caps_locked ? "locked" : "off", (unsigned long)s->frame_cycle,
             (unsigned)PECOM32_MCYCLES_PER_FRAME);
}

/* After a load: the boot mirror as the state has it; the mixer goes on from
 * the loaded moment. */
static void pecom_board_post_load(GemuDevice *d) {
    RcaPecom32State *s = *(RcaPecom32State **)d->priv;
    pecom_maps_sync(s);
    rca_sound_post_load(&s->snd);
}

static const GemuDeviceType pecom_board_type = {
    .name = "pecom-board", .desc = "Pecom 32/64 board (RAM, ROM, keyboard)",
    .size = sizeof(RcaPecom32State *), .describe = pecom_board_describe,
    .post_load = pecom_board_post_load,
};

#define B(field) ok &= GEMU_STATE_MEMBER(d, "", s, field)
/* The board's state: the RAM, the boot mirror, the I/O group, CAPS LOCK,
 * the beam.  Not saved: the ROM (loaded), the keys held (the host's). */
static bool pecom_board_state(RcaPecom32State *s, GemuDevice *d) {
    bool ok = gemu_state_pages(d, "ram1", &s->ram1_pages) && gemu_state_pages(d, "ram2", &s->ram2_pages);
    B(boot_mirror); B(iogroup); B(caps_locked); B(caps_key_prev); B(frame_cycle);
    return ok;
}
#undef B

static void pecom_screen_update(void *ud, GemuBitmap *bmp, const GemuRect *clip) {
    (void)clip;
    cdp1869_render(((RcaPecom32State *)ud)->vis, bmp->pix);
}

static bool pecom_core_fail(RcaPecomCore *c) {
    gemu_err("gemu-rca: pecom32: core machine: %s\n", gemu_machine_error(c->machine)[0]
             ? gemu_machine_error(c->machine) : "a device couldn't be added");
    return false;
}

/* The VIS's settings on this board (cdp1869_reset puts some back). */
static void pecom_vis_setup(RcaPecom32State *s) {
    cdp1869_set_page_ram_mask(s->vis, 0x3FFu);  /* 1 KB page RAM */
    cdp1869_set_char_stride(s->vis, 16u);        /* 16 scan lines / char */
    cdp1869_set_block_cpu_access(s->vis, true);  /* block during active display */
}

static bool pecom_core_build(RcaPecom32State *s) {
    const RcaConfig *cfg = s->cfg;
    RcaPecomCore *c = s->core = calloc(1, sizeof *c);
    if (!c || !(c->machine = gemu_machine_new("pecom32"))) {
        gemu_err("gemu-rca: out of memory\n");
        return false;
    }
    bool ok = (c->board = gemu_device_add(c->machine, &pecom_board_type, "board", NULL, NULL)) != NULL &&
              (c->cpu = gemu_device_add(c->machine, &gemu_cdp1802_type, "cpu", NULL, NULL)) != NULL &&
              (c->vis = gemu_device_add(c->machine, &gemu_cdp1869_type, "vis", NULL, NULL)) != NULL;
    if (ok && cfg->sound_hw == RCA_SOUND_PCSPK)
        ok = (c->tone = gemu_device_add(c->machine, &gemu_tone_type, "tone", NULL, "freq=250")) != NULL;
    if (ok) {
        *(RcaPecom32State **)c->board->priv = s;
        ok = pecom_board_state(s, c->board);
    }
    if (!ok || !gemu_machine_init(c->machine))
        return pecom_core_fail(c);
    s->cpu = gemu_cdp1802(c->cpu);
    s->vis = gemu_cdp1869(c->vis);
    rca_sound_init(&s->snd, c->machine, c->tone, s->cpu, PECOM_TONE_HZ);
    Cdp1802 *cpu = s->cpu;
    cpu->mem_read  = pecom_mem_read;
    cpu->mem_write = pecom_mem_write;
    cpu->io_in     = pecom_io_in;
    cpu->io_out    = pecom_io_out;
    cpu->q_out     = pecom_q_out;
    cpu->io_ud     = cpu->panic_ud = s;
    cpu->panic     = pecom_cpu_panic;
    pecom_vis_setup(s);
    ok = pecom_bus_build(s) && gemu_cdp1802_exec(c->cpu, PECOM_MCYCLE_HZ, pecom_run, s) != NULL &&
         (c->screen = gemu_screen_new(c->board, "screen")) != NULL &&
         gemu_screen_set_size(c->screen, CDP1869_VISIBLE_W, CDP1869_VISIBLE_H);
    if (ok) {
        gemu_screen_set_update(c->screen, pecom_screen_update, s);
        gemu_screen_set_palette(c->screen, pecom_palette, 8);
    }
    if (!ok || !gemu_machine_start(c->machine))
        return pecom_core_fail(c);
    gemu_monitor_attach_machine(s->monitor, c->machine, "program");
    return true;
}

/* One frame: the machine run to the frame's end (from wherever the beam
 * is), then, at a frame's end, VBlank for the host's turn (page and
 * character RAM writable, EF1 the CTRL key alone); the frame's sound out. */
static void pecom_frame(RcaPecom32State *s) {
    RcaPecomCore *c = s->core;
    unsigned left = (unsigned)(PECOM32_MCYCLES_PER_FRAME - s->frame_cycle);
    gemu_machine_run_until(c->machine, gemu_machine_time(c->machine) + gemu_clocks(PECOM_MCYCLE_HZ, left));
    if (s->frame_cycle == 0) {
        s->vis->non_display = true;
        s->cpu->EF[0] = !s->key_ctrl;
        gemu_screen_frame_begin(c->screen);
    }
    rca_sound_frame(&s->snd, left, PECOM_MCYCLE_HZ);
}

/* The ROM (16 KB for Pecom 32, 32 KB across two chips for Pecom 64); its
 * size says which. */
static bool pecom_load_roms(RcaPecom32State *s, const RcaConfig *cfg, bool say) {
    s->rom_size = 0;
    for (int i = 0; i < cfg->n_roms; i++) {
        uint32_t off = cfg->roms[i].addr, len = 0;
        GemuMemory tmp;
        tmp.data = s->rom;
        tmp.size = PECOM64_ROM_SIZE;
        if (!gemu_mem_load_file(&tmp, off, cfg->roms[i].path, &len)) {
            if (say) gemu_err("gemu-rca: pecom32: failed to load '%s'\n", cfg->roms[i].path);
            if (say) return false;
            continue;
        }
        if (off + len > s->rom_size) s->rom_size = off + len;
        if (say) {
            gemu_log("gemu-rca: %lu bytes @ ROM+0x%04lX  <- %s\n",
                     (unsigned long)len, (unsigned long)off, cfg->roms[i].path);
            gemu_monitor_register_rom(s->monitor, off, len, cfg->roms[i].path);
        }
    }
    return true;
}

RcaPecom32State *rca_pecom32_create(const RcaConfig *cfg) {
    RcaPecom32State *s = calloc(1, sizeof(*s));
    if (!s) return NULL;

    s->cfg         = cfg;
    s->boot_mirror = true;
    s->iogroup     = 0;
    s->rom  = calloc(1, PECOM64_ROM_SIZE);
    s->ram1 = calloc(1, PECOM32_RAM1_SIZE);
    s->ram2 = calloc(1, PECOM32_RAM2_SIZE);
    if (!s->rom || !s->ram1 || !s->ram2) {
        gemu_err("gemu-rca: out of memory\n");
        rca_pecom32_destroy(s);
        return NULL;
    }
    s->ram1_pages.mem = s->ram1;
    s->ram1_pages.pages = PECOM32_RAM1_SIZE / 256;
    s->ram2_pages.mem = s->ram2;
    s->ram2_pages.pages = PECOM32_RAM2_SIZE / 256;

    GemuMonitor *mon = s->monitor = gemu_monitor_create();
    if (!mon) {
        rca_pecom32_destroy(s);
        return NULL;
    }
    GemuMonMemory mem;
    memset(&mem, 0, sizeof(mem));
    mem.read = pecom_mon_read;
    mem.write = pecom_mon_write;
    mem.ud = s;
    mem.addr_bits = 16;
    mem.big_endian = true;
    gemu_monitor_set_memory(mon, &mem);
    gemu_monitor_set_cpu_state_cb(mon, pecom_mon_cpu_state, s);
    rca_sound_set_wav(&s->snd, mon);

    if (!pecom_load_roms(s, cfg, true) || !pecom_core_build(s)) {
        rca_pecom32_destroy(s);
        return NULL;
    }
    return s;
}

static void rca_pecom32_reset(RcaPecom32State *s, const RcaConfig *cfg) {
    cdp1802_reset(s->cpu);
    cdp1869_reset(s->vis);
    pecom_vis_setup(s);
    rca_sound_gate(&s->snd, false);

    s->boot_mirror = true;
    s->iogroup     = 0;
    s->key_shift   = false;
    s->key_ctrl    = false;
    s->key_esc     = false;
    s->caps_locked = false;
    s->caps_key_prev = false;
    s->typed_n = s->typed_char = s->typed_frames = s->typed_gap = 0;
    s->typing = s->typed_caps = false;

    memset(s->keys, 0, sizeof(s->keys));
    pecom_load_roms(s, cfg, false);
    pecom_maps_sync(s);
}

void rca_pecom32_destroy(RcaPecom32State *s) {
    if (!s) return;
    if (s->core) {
        if (s->core->machine) {
            rca_sound_close(&s->snd);
            gemu_machine_free(s->core->machine);
        }
        free(s->core);
    }
    gemu_monitor_destroy(s->monitor);
    free(s->rom);
    free(s->ram1);
    free(s->ram2);
    free(s);
}

/* ── Input polling ───────────────────────────────────────────────────────── */

static void pecom_press(uint8_t keys[64], const char *name) {
    for (size_t i = 0; i < PECOM_N_KEYS; i++) {
        if (strcmp(name, pecom_keymap[i].name) == 0) {
            keys[pecom_keymap[i].row] |= (uint8_t)(1u << pecom_keymap[i].bit);
            return;
        }
    }
}

/* How the Pecom types a character.  The ROM reads EF3 and EF2 with the
 * key: EF3 high, letters come out lower case and SHIFT is ignored; EF3 low,
 * letters are upper case, and with SHIFT lower case, and SHIFT takes 0x10
 * from the digits, ":", ";" and "=" and adds it to ",", "." and "/". */
#define PECOM_TYPE_FRAMES 3   /* frames a typed character is down, at least */
#define PECOM_TYPE_GAP    2   /* and then up */
enum { PECOM_TYPE_LOWER, PECOM_TYPE_UPPER, PECOM_TYPE_SHIFT };

/* c's Pecom key and lines (false: the Pecom has none), and the host key
 * that types it (a US keyboard's). */
static bool pecom_typed(uint32_t c, const char **key, int *mode, const char **host) {
    static const char shifted[]      = "!\"#$%&'()*+<->?";   /* the Pecom's... */
    static const char unshifted[]    = "123456789:;,=./";    /* ...with SHIFT */
    static const char us_shifted[]   = "!@#$%^&*()_+:\"<>?";
    static const char us_unshifted[] = "1234567890-=;',./";
    static const char keys[]         = "0123456789:;,=./abcdefghijklmnopqrstuvwxyz";
    static char names[128][2];       /* a key's name: its character */
    const char *p;
    uint32_t k = c, hk = c;          /* the Pecom's key; the host's */
    *mode = PECOM_TYPE_LOWER;
    if (c == '\r') { *key = "Return"; *host = "Return";    return true; }
    if (c == '\b') { *key = "End";    *host = "Backspace"; return true; }
    if (c == ' ')  { *key = "Space";  *host = "Space";     return true; }
    if (c <= ' ' || c >= 0x7f) return false;
    if (c >= 'A' && c <= 'Z') {
        k = hk = c | 0x20u;
        *mode = PECOM_TYPE_UPPER;
    } else if ((p = strchr(shifted, (int)c)) != NULL) {
        k = (uint8_t)unshifted[p - shifted];
        *mode = PECOM_TYPE_SHIFT;
    }
    if ((p = strchr(us_shifted, (int)c)) != NULL) hk = (uint8_t)us_unshifted[p - us_shifted];
    if (!strchr(keys, (int)k)) return false;
    names[k][0]  = (char)k;
    names[hk][0] = (char)hk;
    *key  = names[k];
    *host = names[hk];
    return true;
}

/* name: the host key of a character typed or waiting. */
static bool pecom_typing_key(const RcaPecom32State *s, const char *name) {
    const char *key, *host;
    int mode;
    for (int i = -1; i < (int)s->typed_n; i++) {
        uint32_t c = i < 0 ? s->typed_char : s->typed_queue[i];
        if (c && pecom_typed(c, &key, &mode, &host) && strcmp(host, name) == 0) return true;
    }
    return false;
}

static void pecom_poll_keys(RcaPecom32State *s, GemuDisplay *display) {
    /* Characters typed: those the Pecom can type wait their turn.  A
     * character the host repeats while its key is held is left out: the
     * ROM repeats a held key itself. */
    uint32_t c;
    while ((c = gemu_display_pop_raw_key(display)) != 0) {
        const char *key, *host;
        int mode;
        if (!pecom_typed(c, &key, &mode, &host)) continue;
        if (c == s->typed_char && s->typed_frames >= PECOM_TYPE_FRAMES &&
            gemu_display_is_key_held(display, host)) continue;
        if (s->typed_n < sizeof(s->typed_queue)) s->typed_queue[s->typed_n++] = (uint8_t)c;
    }

    /* Held keys, but not the host keys of characters typed or waiting (the
     * Pecom's key for "*" is ":", not the "8" held to type it). */
    memset(s->keys, 0, sizeof(s->keys));
    for (size_t i = 0; i < PECOM_N_KEYS; i++) {
        if (gemu_display_is_key_held(display, pecom_keymap[i].name) &&
            !pecom_typing_key(s, pecom_keymap[i].name))
            s->keys[pecom_keymap[i].row] |= (uint8_t)(1u << pecom_keymap[i].bit);
    }
    /* Backspace is the Pecom's BS/DEL key (the "End" matrix position). */
    if (gemu_display_is_key_held(display, "Backspace") && !pecom_typing_key(s, "Backspace"))
        pecom_press(s->keys, "End");

    /* The character being typed. */
    bool shift = gemu_display_is_key_held(display, "Left Shift")
              || gemu_display_is_key_held(display, "Right Shift");
    s->typing = false;
    if (s->typed_gap) {
        s->typed_gap--;
    } else if (!s->typed_char && s->typed_n) {
        s->typed_char = s->typed_queue[0];
        s->typed_frames = 0;
        memmove(s->typed_queue, s->typed_queue + 1, --s->typed_n);
    }
    if (s->typed_char) {
        const char *key, *host;
        int mode;
        pecom_typed(s->typed_char, &key, &mode, &host);
        if (s->typed_frames < PECOM_TYPE_FRAMES || gemu_display_is_key_held(display, host)) {
            if (s->typed_frames < 255) s->typed_frames++;
            pecom_press(s->keys, key);
            s->typing = true;
            s->typed_caps = mode != PECOM_TYPE_LOWER;
            shift = mode == PECOM_TYPE_SHIFT;
        } else {
            s->typed_char = 0;
            s->typed_gap = PECOM_TYPE_GAP;
        }
    }

    s->key_esc   = gemu_display_is_key_held(display, "Escape");
    s->key_shift = shift;
    s->key_ctrl  = gemu_display_is_key_held(display, "Left Ctrl")
                || gemu_display_is_key_held(display, "Right Ctrl");

    /* Caps Lock toggles the CAPS latch (EF3) on each press. */
    bool caps = gemu_display_is_key_held(display, "CapsLock");
    if (caps && !s->caps_key_prev) s->caps_locked = !s->caps_locked;
    s->caps_key_prev = caps;
}

/* ── Run loop ────────────────────────────────────────────────────────────── */

/* The board's core screen to the window, when the VIS has changed (running,
 * or stepped from the monitor while paused). */
static void pecom_present(RcaPecom32State *s, GemuDisplay *display) {
    if (!s->vis->dirty) return;
    const GemuBitmap *b = gemu_screen_render(s->core->screen);
    gemu_display_render_indexed(display, b->pix, b->pal, b->mask, b->width, b->height);
}

/* The monitor's commands; true: quit. */
static bool pecom_monitor_poll(RcaPecom32State *s, const RcaConfig *cfg) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_QUIT) {
            if (!cfg->no_shutdown) return true;
            gemu_monitor_shutdown_or_pause(s->monitor, true);
        } else if (cmd == GEMU_MON_RESET) {
            rca_pecom32_reset(s, cfg);
        } else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(s->monitor);
            for (uint32_t k = 0; k < n; k++) pecom_step_instruction(s);
        }
    }
    return false;
}

void rca_pecom32_run(RcaPecom32State *s, const RcaConfig *cfg) {
    GemuDisplayConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.fb_width    = CDP1869_VISIBLE_W;
    dc.fb_height   = CDP1869_VISIBLE_H;
    dc.scale       = cfg->display_scale;
    dc.ini_section = "pecom";
    dc.no_menu     = true;                   /* (a keyboard machine: Esc its own) */
    GemuDisplay *display = gemu_display_create(cfg->display_type, &dc);
    if (!display) {
        gemu_err("gemu-rca: pecom32: failed to create display\n");
        return;
    }
    gemu_display_set_monitor(display, s->monitor);
    gemu_monitor_set_input_reset_cb(s->monitor, gemu_display_reset_input_bindings_ud, display);
    gemu_monitor_start(s->monitor);

    GemuMachine *m = s->core->machine;
    while (true) {
        gemu_display_poll(display);
        if (gemu_display_should_quit(display)) break;
        if (gemu_display_reset_requested(display)) {
            gemu_display_clear_flags(display);
            rca_pecom32_reset(s, cfg);
        }
        pecom_poll_keys(s, display);
        if (pecom_monitor_poll(s, cfg)) break;

        bool paused = gemu_monitor_is_paused(s->monitor);
        gemu_display_set_paused(display, paused);
        if (!paused) pecom_frame(s);   /* the cpu device's executor */
        pecom_present(s, display);     /* (paused: shows monitor steps) */

        /* Pace to the machine's time; paused, until a message comes. */
        if (!paused) {
            gemu_machine_pace(m, 0);
        } else {
            gemu_machine_pace_reset(m);
            rca_sound_pause(&s->snd);
            gemu_display_wait(display);
        }
    }

    gemu_log("gemu-rca: %lu machine cycles, %lu instructions\n",
             (unsigned long)s->cpu->cycle_count, (unsigned long)s->cpu->insn_count);
    gemu_monitor_stop(s->monitor);
    gemu_display_destroy(display);
}
