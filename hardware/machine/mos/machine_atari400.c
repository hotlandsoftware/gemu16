/*
 * Atari 400 machine - see hardware/mos/atari400.h for the memory map and the
 * modelling scope of each chip.
 *
 * (GEMU's hardware/machine/mos/machine_atari400.c.  GEMU16: the CPU reads
 * and writes RAM, and reads the OS ROM and the cartridge's bank, in its
 * view (mem, direct[]); everything else goes through the bus's cache.  A
 * run goes a line at a time (mos6502_run()), stopping at the SIO vector
 * and after a WSYNC write; with breakpoints, or paused, an instruction at a
 * time, as GEMU does.  The frame is ANTIC's colour codes; there's no
 * curses text view.)
 */
#include "atari400.h"
#include "gemu/console.h"
#include "gemu/screendump.h"
#include "antic_state.h"
#include "pokey_state.h"
#include "controller/pia6821_state.h"
#include "mos6502_state.h"
#include "gemu/args.h"
#include "gemu/dev/device.h"
#include "gemu/dev/option.h"
#include "gemu/dev/state.h"
#include "gemu/dev/line.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/dev/space.h"
#include "gemu/dev/space_cache.h"
#include "gemu/util.h"
#include <i86.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Input action table ─────────────────────────────────────────────────── */

static const GemuActionDef a400_actions[A400_NUM_ACTIONS] = {
    { "p1_up",    GEMU_ACTION(A400_ACT_UP),     "Up" },
    { "p1_down",  GEMU_ACTION(A400_ACT_DOWN),   "Down" },
    { "p1_left",  GEMU_ACTION(A400_ACT_LEFT),   "Left" },
    { "p1_right", GEMU_ACTION(A400_ACT_RIGHT),  "Right" },
    { "p1_fire",  GEMU_ACTION(A400_ACT_FIRE),   "Left Alt" },
    { "start",    GEMU_ACTION(A400_ACT_START),  "F2" },
    { "select",   GEMU_ACTION(A400_ACT_SELECT), "F3" },
    { "option",   GEMU_ACTION(A400_ACT_OPTION), "F4" },
    { "break",    GEMU_ACTION(A400_ACT_BREAK),  "F7" },
};

/* ── Keyboard: host character → POKEY scan code ─────────────────────────── */

/* 6-bit scan code | 0x40 (shift) | 0x80 (ctrl); 0xFF = no mapping.
 * Layout per the Atari 400/800 keyboard matrix (OS listings, appendix). */
static uint8_t a400_char_to_code(uint32_t cp) {
    static const struct { uint8_t ch; uint8_t code; } tab[] = {
        {'l',0x00},{'j',0x01},{';',0x02},{'k',0x05},{'+',0x06},{'*',0x07},
        {'o',0x08},{'p',0x0A},{'u',0x0B},{'\r',0x0C},{'i',0x0D},{'-',0x0E},
        {'=',0x0F},{'v',0x10},{'c',0x12},{'b',0x15},{'x',0x16},{'z',0x17},
        {'4',0x18},{'3',0x1A},{'6',0x1B},{0x1B,0x1C},{'5',0x1D},{'2',0x1E},
        {'1',0x1F},{',',0x20},{' ',0x21},{'.',0x22},{'n',0x23},{'m',0x25},
        {'/',0x26},{'r',0x28},{'e',0x2A},{'y',0x2B},{'\t',0x2C},{'t',0x2D},
        {'w',0x2E},{'q',0x2F},{'9',0x30},{'0',0x32},{'7',0x33},{'\b',0x34},
        {'8',0x35},{'<',0x36},{'>',0x37},{'f',0x38},{'h',0x39},{'d',0x3A},
        {'g',0x3D},{'s',0x3E},{'a',0x3F},
        /* shifted symbols, Atari layout */
        {'!',0x5F},{'"',0x5E},{'#',0x5A},{'$',0x58},{'%',0x5D},{'&',0x5B},
        {'\'',0x73},{'@',0x75},{'(',0x70},{')',0x72},{':',0x42},{'\\',0x46},
        {'^',0x47},{'_',0x4E},{'|',0x4F},{'?',0x66},{'[',0x60},{']',0x62},
    };
    if (cp == 0x7F) cp = '\b';
    if (cp >= 'A' && cp <= 'Z')          /* uppercase = shift + letter */
        return (uint8_t)(a400_char_to_code(cp - 'A' + 'a') | 0x40u);
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (tab[i].ch == cp) return tab[i].code;
    return 0xFF;
}

static void a400_queue_key(Atari400State *s, uint8_t code) {
    int32_t next = (s->keyq_tail + 1) % A400_KEYQ_LEN;
    if (next == s->keyq_head) return;    /* queue full - drop */
    s->keyq[s->keyq_tail] = code;
    s->keyq_tail = next;
}

static void a400_queue_char(Atari400State *s, uint32_t cp) {
    uint8_t code = a400_char_to_code(cp);
    if (code != 0xFF) a400_queue_key(s, code);
}

static void a400_irq_update(Atari400State *s);

/* Pace queued keys: press for 3 frames, release, 2 frames gap.  The OS
 * keyboard IRQ handler has its own debounce (KEYDEL) that eats keys
 * arriving faster than this. */
static void a400_key_pump(Atari400State *s) {
    if (s->key_hold_frames > 0) {
        if (--s->key_hold_frames == 0) {
            pokey_key_up(&s->pokey);
            s->key_gap_frames = 2;
        }
    } else if (s->key_gap_frames > 0) {
        s->key_gap_frames--;
    } else if (s->keyq_head != s->keyq_tail) {
        pokey_key_down(&s->pokey, s->keyq[s->keyq_head]);
        s->keyq_head = (s->keyq_head + 1) % A400_KEYQ_LEN;
        s->key_hold_frames = 3;
    }
    a400_irq_update(s);
}

/* Ctrl+arrow = Atari cursor movement (ctrl + -, =, +, *). */
static void a400_poll_cursor_keys(Atari400State *s) {
    static const char *names[4] = { "Up", "Down", "Left", "Right" };
    static const uint8_t codes[4] = { 0x8E, 0x8F, 0x86, 0x87 };
    if (!s->display) return;
    bool ctrl = gemu_display_is_key_held(s->display, "Left Ctrl") ||
                gemu_display_is_key_held(s->display, "Right Ctrl");
    for (int i = 0; i < 4; i++) {
        bool held = gemu_display_is_key_held(s->display, names[i]);
        if (held && !s->prev_arrow[i] && ctrl)
            a400_queue_key(s, codes[i]);
        s->prev_arrow[i] = held;
    }
}

/* ── PIA / GTIA input callbacks ─────────────────────────────────────────── */

static uint8_t a400_pia_read_pa(void *ud) {
    Atari400State *s = ud;
    uint8_t v = 0xFF;                     /* directions active low */
    if (s->held_actions & GEMU_ACTION(A400_ACT_UP))    v &= (uint8_t)~0x01;
    if (s->held_actions & GEMU_ACTION(A400_ACT_DOWN))  v &= (uint8_t)~0x02;
    if (s->held_actions & GEMU_ACTION(A400_ACT_LEFT))  v &= (uint8_t)~0x04;
    if (s->held_actions & GEMU_ACTION(A400_ACT_RIGHT)) v &= (uint8_t)~0x08;
    return v;
}

static uint8_t a400_pia_read_pb(void *ud) {
    (void)ud;
    return 0xFF;                          /* sticks 3/4 absent */
}

static uint8_t a400_consol(const Atari400State *s) {
    uint8_t v = 0x07;                     /* active low, none pressed */
    if (s->held_actions & GEMU_ACTION(A400_ACT_START))  v &= (uint8_t)~0x01;
    if (s->held_actions & GEMU_ACTION(A400_ACT_SELECT)) v &= (uint8_t)~0x02;
    if (s->held_actions & GEMU_ACTION(A400_ACT_OPTION)) v &= (uint8_t)~0x04;
    return v;
}

/* ── Memory map ─────────────────────────────────────────────────────────── */

static bool a400_maxflash_control(Atari400State *s, uint16_t addr) {
    if (addr < 0xD500u || addr > 0xD5FFu) return false;
    if (s->cart_type == 41u) {
        /* The 1Mbit cartridge decodes only D500-D51F.  The rest of CCTL
         * must not alias it: SDX probes other cartridge implementations. */
        if (addr > 0xD51Fu) return false;
        s->cart_bank = (uint8_t)(addr & 0x0Fu);
        s->cart_enabled = (addr & 0x10u) == 0;
        return true;
    }
    if (s->cart_type == 42u) {
        s->cart_bank = (uint8_t)(addr & 0x7Fu);
        s->cart_enabled = (addr & 0x80u) == 0;
        return true;
    }
    return false;
}

/* ── The bus as a core space (stage T2) ──────────────────────────────────────
 * "program", 16 bits:
 *   RAM from $0000 (ram_size); the OS ROM at $D800 (read-only);
 *   GTIA $D000, POKEY $D200, PIA $D300, ANTIC $D400 (WSYNC), CCTL $D500
 *   (the Maxflash banking), one page each; the rest of $D000-$D7FF is
 *   unmapped and reads $FF;
 *   at priority 1, Axlon's window on $4000-$7FFF (bank 1-63) and its bank
 *   selects at $0FC0-$0FFF (a write also lands in RAM: the handler has no
 *   read and passes it on) and $CFC0-$CFFF;
 *   at priority 2, the cartridge: its ROM read-only, and a handler that
 *   drops writes, so RAM under it isn't written.
 * a400_maps_sync() points the cartridge and Axlon windows after anything
 * that moves them.  The NMI (ANTIC's VBI) and /IRQ (POKEY) are lines.
 * (GEMU16: POKEY's /IRQ is set as POKEY changes, not before each
 * instruction: the 6502 looks at it as an instruction begins.) */
static void a400_maps_sync(Atari400State *s);

static uint8_t bus_gtia_r(void *ud, uint32_t off) {
    Atari400State *s = ud;
    uint8_t trig[4] = { 1, 1, 1, 1 };
    if (s->held_actions & GEMU_ACTION(A400_ACT_FIRE)) trig[0] = 0;
    return gtia_reg_read(&s->antic, (uint8_t)off, a400_consol(s), trig);
}
static void bus_gtia_w(void *ud, uint32_t off, uint8_t v) {
    gtia_reg_write(&((Atari400State *)ud)->antic, (uint8_t)off, v);
}
static uint8_t bus_pokey_r(void *ud, uint32_t off) {
    Atari400State *s = ud;
    uint8_t v = pokey_read(&s->pokey, (uint8_t)off);
    a400_irq_update(s);
    return v;
}
static void bus_pokey_w(void *ud, uint32_t off, uint8_t v) {
    Atari400State *s = ud;
    pokey_write(&s->pokey, (uint8_t)off, v);
    a400_irq_update(s);
}
static uint8_t bus_pia_r(void *ud, uint32_t off) {
    return pia6821_read(&((Atari400State *)ud)->pia, (unsigned)off & 3u);
}
static void bus_pia_w(void *ud, uint32_t off, uint8_t v) {
    pia6821_write(&((Atari400State *)ud)->pia, (unsigned)off & 3u, v);
}
static uint8_t bus_antic_r(void *ud, uint32_t off) {
    return antic_reg_read(&((Atari400State *)ud)->antic, (uint8_t)off);
}
static void bus_antic_w(void *ud, uint32_t off, uint8_t v) {
    Atari400State *s = ud;
    if ((off & 0x0Fu) == 0x0A) {                       /* WSYNC */
        s->wsync = true;
        s->cpu.run_stop = true;                        /* (the run is to hold) */
    } else {
        antic_reg_write(&s->antic, (uint8_t)off, v);
    }
}
static uint8_t bus_cctl_r(void *ud, uint32_t off) {
    Atari400State *s = ud;
    if (a400_maxflash_control(s, (uint16_t)(0xD500u + off))) a400_maps_sync(s);
    return 0xFF;
}
static void bus_cctl_w(void *ud, uint32_t off, uint8_t v) {
    (void)v;
    bus_cctl_r(ud, off);
}
static void bus_axlon_lo_w(void *ud, uint32_t off, uint8_t v) {
    Atari400State *s = ud;
    s->mem[0x0FC0u + off] = v;           /* the low selectors are ordinary RAM too */
    s->axlon_bank = v & 0x3Fu;
    a400_maps_sync(s);
}
static void bus_axlon_hi_w(void *ud, uint32_t off, uint8_t v) {
    Atari400State *s = ud;
    (void)off;
    s->axlon_bank = v & 0x3Fu;
    a400_maps_sync(s);
}
static void bus_drop_w(void *ud, uint32_t off, uint8_t v) { (void)ud; (void)off; (void)v; }

static const GemuHandlers bus_gtia     = { bus_gtia_r,  NULL, NULL, bus_gtia_w,  NULL, NULL, NULL };
static const GemuHandlers bus_pokey    = { bus_pokey_r, NULL, NULL, bus_pokey_w, NULL, NULL, NULL };
static const GemuHandlers bus_pia      = { bus_pia_r,   NULL, NULL, bus_pia_w,   NULL, NULL, NULL };
static const GemuHandlers bus_antic    = { bus_antic_r, NULL, NULL, bus_antic_w, NULL, NULL, NULL };
static const GemuHandlers bus_cctl     = { bus_cctl_r,  NULL, NULL, bus_cctl_w,  NULL, NULL, NULL };
static const GemuHandlers bus_axlon_lo = { NULL, NULL, NULL, bus_axlon_lo_w, NULL, NULL, NULL };
static const GemuHandlers bus_axlon_hi = { NULL, NULL, NULL, bus_axlon_hi_w, NULL, NULL, NULL };
static const GemuHandlers bus_drop     = { NULL, NULL, NULL, bus_drop_w,     NULL, NULL, NULL };

/* A400Core: see "The core machine" below. */
static GemuSpaceCache *a400_cache(Atari400State *s);

/* (GEMU16: what the CPU doesn't find in its view: through the bus's
 * cache, as GEMU's slots) */
static uint8_t a400_read(uint16_t addr, void *ud) {
    return gemu_space_cache_read8(a400_cache((Atari400State *)ud), addr);
}

static void a400_write(uint16_t addr, uint8_t val, void *ud) {
    gemu_space_cache_write8(a400_cache((Atari400State *)ud), addr, val);
}

/* The CPU's own reads and writes: the monitor's watchpoints see these, not
 * ANTIC's DMA or the SIO handler's (a400_read()/a400_write()).  A hit
 * pauses the monitor; the run stops after the instruction. */
static uint8_t a400_cpu_read(uint16_t addr, void *ud) {
    Atari400State *s = ud;
    gemu_monitor_check_read(s->monitor, addr);
    return a400_read(addr, ud);
}

static void a400_cpu_write(uint16_t addr, uint8_t val, void *ud) {
    Atari400State *s = ud;
    gemu_monitor_check_write(s->monitor, addr);
    a400_write(addr, val, ud);
}

/* ── Reset / screendump / monitor commands ──────────────────────────────── */

static void a400_reset(Atari400State *s) {
    antic_reset(&s->antic);
    pokey_init(&s->pokey);
    pia6821_init(&s->pia);
    s->pia.read_pa = a400_pia_read_pa;
    s->pia.read_pb = a400_pia_read_pb;
    s->pia.ud      = s;
    s->wsync = false;
    s->axlon_bank = 0;
    s->cart_bank = 0;
    s->cart_enabled = s->cart != NULL;
    a400_maps_sync(s);
    s->keyq_head = s->keyq_tail = 0;
    s->key_hold_frames = s->key_gap_frames = 0;
    mos6502_reset(&s->cpu);
    if (s->cfg->has_start_addr) s->cpu.PC = s->cfg->start_addr;
    a400_irq_update(s);
}

static bool a400_screendump(void *ud, const char *path) {
    Atari400State *s = ud;
    return gemu_screendump_indexed_rows(path, (const uint8_t *const *)s->antic.rows,
                                        antic_palette_rgb, 0xFFu, ANTIC_FB_W, ANTIC_FB_H);
}

/* monitor: sendkey <text>  - queue each character (\n = Return) */
static GemuMonCmd a400_cmd_sendkey(GemuMonitor *mon, const char *args, void *ud) {
    Atari400State *s = ud;
    if (!s->cfg->generic_keyboard) {
        gemu_monitor_printf(mon, "sendkey: keyboard device is not attached\n");
        return GEMU_MON_NONE;
    }
    if (!*args) {
        gemu_monitor_printf(mon, "usage: sendkey <text>\n");
        return GEMU_MON_NONE;
    }
    for (const char *p = args; *p; p++)
        a400_queue_char(s, *p == '\n' ? (uint32_t)'\r' : (uint32_t)(uint8_t)*p);
    return GEMU_MON_NONE;
}

static void a400_cpu_state(void *ud, char *buf, size_t buf_len) {
    const Atari400State *s = ud;
    snprintf(buf, buf_len,
             "atari400: pc=%04X a=%02X x=%02X y=%02X p=%02X sp=%02X "
             "cycles=%llu insns=%llu frame=%llu line=%d "
             "dmactl=%02X dlist=%04X nmien=%02X nmist=%02X "
             "colpf=%02X,%02X,%02X,%02X colbk=%02X "
             "irqen=%02X irqst=%02X skstat=%02X audf=%02X,%02X,%02X,%02X",
             s->cpu.PC, s->cpu.A, s->cpu.X, s->cpu.Y, s->cpu.P, s->cpu.SP,
             (unsigned long long)mos6502_cycles(&s->cpu),
             (unsigned long long)mos6502_insns(&s->cpu),
             (unsigned long long)s->frame, s->antic.scanline,
             s->antic.dmactl, s->antic.dlist, s->antic.nmien, s->antic.nmist,
             s->antic.colpf[0], s->antic.colpf[1], s->antic.colpf[2],
             s->antic.colpf[3], s->antic.colbk, s->pokey.irqen,
             (uint8_t)~s->pokey.irq_pending, s->pokey.skstat,
             s->pokey.audf[0], s->pokey.audf[1], s->pokey.audf[2],
             s->pokey.audf[3]);
}

/* Monitor memory view: RAM (including the selected Axlon bank), the active
 * cartridge bank and OS ROM, decoded like a400_read() but without touching
 * the hardware.  $D000-$D7FF (GTIA, POKEY, PIA, ANTIC and the CCTL page,
 * whose accesses switch MaxFlash banks) and open bus return false. */
static bool a400_mon_read(void *ud, uint64_t addr, uint8_t *val) {
    const Atari400State *s = ud;
    if (addr > 0xFFFF) return false;
    if (addr >= 0xD000u && addr < 0xD800u) return false;
    if (s->cart_enabled && s->cart_base && addr >= s->cart_base &&
        addr < (s->cart_type ? 0xC000u : (uint32_t)s->cart_base + s->cart_size)) {
        uint32_t off;
        bool have = true;
        if (s->cart_type == 41u || s->cart_type == 42u)
            off = (uint32_t)s->cart_bank * 0x2000u + (uint32_t)(addr - 0xA000u);
        else if (addr < (uint32_t)s->cart_base + s->cart_size)
            off = (uint32_t)addr - s->cart_base;
        else
            have = false, off = 0;
        if (have) {
            if (!s->cart || off >= s->cart_size) return false;
            *val = s->cart[off];
            return true;
        }
    }
    if (s->axlon_ram && s->axlon_bank && addr >= 0x4000u && addr < 0x8000u) {
        *val = s->axlon_ram[(uint32_t)(s->axlon_bank - 1u) * A400_AXLON_BANK_SIZE +
                            (uint32_t)(addr - 0x4000u)];
        return true;
    }
    if (addr < s->ram_size) { *val = A400_RAM(s, (uint16_t)addr); return true; }
    if (addr >= 0xD800u) { *val = s->os_rom[(uint16_t)addr - 0xD800u]; return true; }
    return false;
}

/* Writes go to RAM only; cartridge-overlaid, ROM and I/O addresses return
 * false.  Axlon bank-select side effects are not triggered. */
static bool a400_mon_write(void *ud, uint64_t addr, uint8_t val) {
    Atari400State *s = ud;
    if (addr > 0xFFFF) return false;
    if (s->cart_enabled && s->cart_base && addr >= s->cart_base &&
        addr < (s->cart_type ? 0xC000u : (uint32_t)s->cart_base + s->cart_size))
        return false;
    if (s->axlon_ram && s->axlon_bank && addr >= 0x4000u && addr < 0x8000u) {
        s->axlon_ram[(uint32_t)(s->axlon_bank - 1u) * A400_AXLON_BANK_SIZE +
                     (uint32_t)(addr - 0x4000u)] = val;
        return true;
    }
    if (addr < s->ram_size) { A400_RAM(s, (uint16_t)addr) = val; return true; }
    return false;
}

/* ── ROM / cartridge loading ────────────────────────────────────────────── */

/* (GEMU16: huge memory from a segment's start, read 32 KB at a time, so no
 * piece crosses a segment) */
static uint8_t __huge *a400_huge_read(FILE *f, uint32_t size) {
    uint8_t __huge *p = halloc((long)size, 1);
    if (!p) { _heapshrink(); p = halloc((long)size, 1); }
    bool bad = !p || FP_OFF(p) != 0;
    for (uint32_t at = 0; !bad && at < size; at += 0x8000uL) {
        size_t k = size - at < 0x8000uL ? (size_t)(size - at) : 0x8000u;
        bad = fread((uint8_t *)(p + at), 1, k, f) != k;
    }
    if (bad && p) { hfree(p); p = NULL; }
    return p;
}

static bool a400_load_file_at(Atari400State *s, const char *path, uint32_t addr) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        gemu_err("atari400: cannot open '%s'\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    bool ok = false;
    if (sz >= 0 && addr >= 0xD800u && addr + (uint32_t)sz <= 0x10000uL) {
        ok = fread(s->os_rom + (addr - 0xD800u), 1, (size_t)sz, f) == (size_t)sz;
    } else if (sz >= 0 && addr + (uint32_t)sz <= ATARI400_RAM_MAX) {
        ok = fread(s->mem + addr, 1, (size_t)sz, f) == (size_t)sz;
    } else {
        gemu_err("atari400: '%s' does not fit at 0x%04lX\n", path, (unsigned long)addr);
    }
    fclose(f);
    if (!ok) gemu_err("atari400: failed to load '%s'\n", path);
    return ok;
}

static uint32_t a400_installed_ram_size(const Atari400State *s) {
    if (s->cfg->axlon1056) return ATARI400_RAM_MAX;
    uint32_t size = s->cfg->mem_size ? s->cfg->mem_size : 0x4000u;
    return size > ATARI400_RAM_MAX ? ATARI400_RAM_MAX : size;
}

static bool a400_load_cart(Atari400State *s, const char *path);

/* ── The Atari 810s (D1: to D8:) ─────────────────────────────────────────────
 * ATR is a sector dump with a 16-byte header.  In double-density images
 * sectors 1-3 remain 128 bytes; later sectors use the size in the header.
 * (GEMU16: a disk is huge memory, up to 16 MB; a 256-byte sector can
 * straddle a 64 KB segment, so it's copied a byte at a time.) */

#define ATR_HEADER 16u

static void a400_drive_unload(A400Drive *dr) {
    if (dr->file) fclose(dr->file);
    if (dr->data) hfree(dr->data);
    dr->file = NULL;
    dr->data = NULL;
    dr->size = 0;
    dr->sector_size = 0;
    dr->sectors = 0;
    dr->readonly = dr->snapshot = false;
}

static void a400_drives_free(Atari400State *s) {
    for (int u = 0; u < MOS_ATARI_MAX_DRIVES; u++) a400_drive_unload(&s->drive[u]);
}

static bool a400_any_drive(const Atari400State *s) {
    for (int u = 0; u < MOS_ATARI_MAX_DRIVES; u++)
        if (s->drive[u].present) return true;
    return false;
}

/* Put the image at path in the drive.  readonly and snapshot: the -drive
 * options; a file that can't be opened for writing write-protects the disk
 * too.  Otherwise the file stays open for the sectors written back. */
static bool a400_drive_load(A400Drive *dr, const char *path, bool readonly, bool snapshot) {
    bool writable = !readonly && !snapshot;
    FILE *f = fopen(path, writable ? "r+b" : "rb");
    if (!f && writable) {                       /* a read-only file: write-protected */
        f = fopen(path, "rb");
        writable = false;
        readonly = true;
    }
    if (!f) {
        gemu_err("atari400: D%d: cannot open floppy '%s'\n", dr->unit, path);
        return false;
    }
    uint8_t h[ATR_HEADER];
    if (fread(h, 1, sizeof(h), f) != sizeof(h) || h[0] != 0x96 || h[1] != 0x02) {
        gemu_err("atari400: D%d: '%s' is not an ATR floppy image\n", dr->unit, path);
        fclose(f);
        return false;
    }
    uint32_t paragraphs = (uint32_t)h[2] | ((uint32_t)h[3] << 8) |
                          ((uint32_t)h[6] << 16) | ((uint32_t)h[7] << 24);
    uint32_t declared_bytes = paragraphs * 16u;
    uint16_t sector_size = (uint16_t)(h[4] | ((uint16_t)h[5] << 8));
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long file_size = ftell(f);
    if (file_size < (long)ATR_HEADER || fseek(f, ATR_HEADER, SEEK_SET) != 0) { fclose(f); return false; }
    uint32_t bytes = (uint32_t)file_size - ATR_HEADER;
    if ((sector_size != 128 && sector_size != 256) || bytes < 3u * 128u ||
        (sector_size == 128 && bytes % 128u != 0) ||
        (sector_size == 256 && (bytes - 3u * 128u) % 256u != 0)) {
        gemu_err("atari400: D%d: unsupported ATR geometry in '%s'\n", dr->unit, path);
        fclose(f);
        return false;
    }
    if (bytes != declared_bytes)
        gemu_err("atari400: D%d: warning: ATR header declares %lu bytes, "
                 "using %lu-byte file payload\n", dr->unit, (unsigned long)declared_bytes,
                 (unsigned long)bytes);
    uint8_t __huge *data = a400_huge_read(f, bytes);
    if (!data) {
        gemu_err("atari400: D%d: truncated ATR image '%s'\n", dr->unit, path);
        fclose(f);
        return false;
    }
    if (!writable) {
        fclose(f);
        f = NULL;
    }
    a400_drive_unload(dr);
    dr->data = data;
    dr->size = bytes;
    dr->sector_size = sector_size;
    dr->sectors = sector_size == 128 ? bytes / 128u :
                  3u + (bytes - 3u * 128u) / sector_size;
    dr->file = f;
    dr->readonly = readonly;
    dr->snapshot = snapshot;
    gemu_log("atari400: D%d: floppy '%s' (%lu sectors, %u-byte density%s)\n",
             dr->unit, path, (unsigned long)dr->sectors, sector_size,
             readonly ? ", write-protected" : snapshot ? ", snapshot" : "");
    return true;
}

/* Sector `sec` (1-based): where it is in the payload and how long; false
 * for a sector the disk hasn't got. */
static bool a400_drive_sector(const A400Drive *dr, uint32_t sec, uint32_t *off, uint32_t *len) {
    if (sec == 0 || sec > dr->sectors) return false;
    *len = sec <= 3 ? 128u : dr->sector_size;
    *off = sec <= 3 ? (sec - 1u) * 128u : 3u * 128u + (sec - 4u) * dr->sector_size;
    return *off + *len <= dr->size;
}

/* Payload bytes [off, off + len) to the image file, as the drive writes
 * them (nothing to do with snapshot=on: they stay in memory). */
static bool a400_drive_write_back(A400Drive *dr, uint32_t off, uint32_t len) {
    uint8_t buf[256];
    bool ok;
    if (!dr->file) return true;
    ok = fseek(dr->file, (long)(ATR_HEADER + off), SEEK_SET) == 0;
    while (ok && len) {
        unsigned k = len < sizeof buf ? (unsigned)len : (unsigned)sizeof buf;
        for (unsigned i = 0; i < k; i++) buf[i] = dr->data[off + i];
        ok = fwrite(buf, 1, k, dr->file) == k;
        off += k;
        len -= k;
    }
    if (ok && fflush(dr->file) == 0)
        return true;
    gemu_err("atari400: D%d: writing to the image failed\n", dr->unit);
    return false;
}

/* ── The core machine (stage T) ──────────────────────────────────────────────
 * As the NES's (stage N1): the parts stay where Atari400State keeps them;
 * each device describes its part and registers its state.  board: RAM, the
 * WSYNC hold, the keyboard queue and the frame count; cpu; antic (ANTIC and
 * GTIA, modelled as one); pokey; pia; cart: the slot and its bank; axlon
 * (-device axlon1056): the banked RAM; fdd (the 810, a high-level trap on
 * the OS's SIO vector, no state of its own; the disk is read-only). */
typedef struct A400Core {
    GemuMachine *machine;
    GemuDevice  *board, *cpu, *antic, *pokey, *pia, *cart, *axlon, *fdd;
    /* T2: the bus, the windows on it, the CPU's cache of its decode */
    GemuSpace   *bus;
    GemuMapping *cart_rom, *cart_drop, *axlon_win;
    uint16_t     cart_lo;              /* the cartridge mappings' range, [lo, hi) */
    uint32_t     cart_hi;
    GemuSpaceCache cache;
    GemuLine    *nmi, *irq;            /* ANTIC's VBI, POKEY's /IRQ */
    GemuLineIn  *cpu_nmi, *cpu_irq;
    /* T3: the 6502 runs the machine (a400_exec_run()) */
    GemuExecutor *exec;
    uint64_t     run_start;            /* the CPU's cycles when this run began */
    bool         stopped;              /* the last run ended at a breakpoint or a pause */
    bool         frame_done;           /* ... or it finished a frame */
    /* T4: ANTIC's picture */
    GemuScreen  *screen;
    /* GEMU16: the cartridge's copy in the CPU's view, and the RAM it covers */
    uint8_t     *ram_under;            /* 16 KB: RAM (GEMU's ram[]) at [view_lo, view_hi) */
    bool         view_on;
    uint16_t     view_lo;
    uint32_t     view_hi;
    uint32_t     view_off;             /* the bank's offset in the image */
    unsigned     view_gen, cart_gen;   /* which image (a400_load_cart()) */
    void        *axlon_blocks[A400_AXLON_EXT_BANKS];
} A400Core;

static GemuSpaceCache *a400_cache(Atari400State *s) { return &s->core->cache; }

/* The CPU's and ANTIC's reads (and the CPU's writes) without a call: the
 * pages a400_read() serves from plain memory (RAM, the OS ROM, the
 * cartridge), which a read does nothing else to.  Axlon's banks 1-63 and
 * the low bank selects' page (writes) go through the bus.  None while
 * watchpoints are set or mem_read isn't a400_cpu_read().  Worked out again
 * whenever the windows move (a400_maps_sync()) and at the start of a run
 * (a400_exec_run()) and of the monitor's steps. */
static void a400_fast_refresh(Atari400State *s) {
    A400Core *c = s->core;
    memset(s->cpu.direct, 0, sizeof s->cpu.direct);
    s->antic.direct = NULL;
    if (!c || !c->bus || s->cpu.mem_read != a400_cpu_read ||
        gemu_monitor_has_mem_breakpoints(s->monitor))
        return;
    unsigned p;
    for (p = 0; p < (s->ram_size >> 8); p++) s->cpu.direct[p] = MOS6502_DIRECT_RD | MOS6502_DIRECT_WR;
    if (s->axlon_ram) {
        s->cpu.direct[0x0F] = MOS6502_DIRECT_RD;
        if (s->axlon_bank)
            for (p = 0x40; p < 0x80; p++) s->cpu.direct[p] = 0;
    }
    if (c->view_on)
        for (p = c->view_lo >> 8; p < (c->view_hi >> 8); p++) s->cpu.direct[p] = MOS6502_DIRECT_RD;
    for (p = 0xD8; p < 0x100; p++) s->cpu.direct[p] = MOS6502_DIRECT_RD;
    s->cpu.mem = s->mem;
    s->antic.direct = s->cpu.direct;
    s->antic.fast_mem = s->mem;
}

static bool a400_bus_build(Atari400State *s) {
    A400Core *c = s->core;
    if (!(c->bus = gemu_space_new(c->machine, "program", 16, 8, GEMU_LITTLE_ENDIAN)))
        return false;
    c->cache.space = c->bus;
    GemuMapping *ram = NULL, *os = NULL;
    bool ok = (ram = gemu_space_map_ram(c->bus, 0x0000, s->ram_size, (GemuHuge)s->mem, 0, 0)) != NULL &&
              (os = gemu_space_map_ram(c->bus, 0xD800, ATARI400_OS_SIZE, (GemuHuge)s->os_rom,
                                       GEMU_MAP_READONLY, 0)) != NULL &&
              gemu_space_map(c->bus, 0xD000, 0x100, &bus_gtia, s, 0, 0) &&
              gemu_space_map(c->bus, 0xD200, 0x100, &bus_pokey, s, 0, 0) &&
              gemu_space_map(c->bus, 0xD300, 0x100, &bus_pia, s, 0, 0) &&
              gemu_space_map(c->bus, 0xD400, 0x100, &bus_antic, s, 0, 0) &&
              gemu_space_map(c->bus, 0xD500, 0x100, &bus_cctl, s, 0, 0);
    if (ok) {
        gemu_mapping_set_name(ram, "RAM");
        gemu_mapping_set_name(os, "OS ROM");
    }
    if (ok && s->axlon_ram)
        ok = gemu_space_map(c->bus, 0x0FC0, 0x40, &bus_axlon_lo, s, 1, 0) &&
             gemu_space_map(c->bus, 0xCFC0, 0x40, &bus_axlon_hi, s, 1, 0) &&
             (c->axlon_win = gemu_space_map_ram(c->bus, 0x4000, A400_AXLON_BANK_SIZE, s->axlon_ram, 0, 1));
    if (ok && c->axlon_win)
        gemu_mapping_set_name(c->axlon_win, "Axlon bank");
    if (ok) a400_maps_sync(s);
    return ok;
}

/* The cartridge's window (where it is, which bank, whether it's switched
 * on) and Axlon's (which bank, if any): after a cartridge change, a reset,
 * CCTL, an Axlon select and a load.  (GEMU16: and the CPU's view: the
 * bank's copy in, the RAM it covers aside, and back; ram_kb[].) */
static void a400_maps_sync(Atari400State *s) {
    A400Core *c = s->core;
    if (!c || !c->bus) return;
    bool on = s->cart && s->cart_base && s->cart_enabled;
    uint16_t lo = s->cart ? s->cart_base : 0;
    uint32_t hi = !s->cart ? 0 : s->cart_type ? 0xC000u : (uint32_t)s->cart_base + s->cart_size;
    bool maxflash = s->cart_type == 41u || s->cart_type == 42u;
    uint32_t off = maxflash ? (uint32_t)s->cart_bank * 0x2000u : 0;
    GemuHuge ptr = !s->cart ? NULL : s->cart + off;
    if (c->cart_rom && (c->cart_lo != lo || c->cart_hi != hi || !ptr)) {
        gemu_mapping_remove(c->cart_rom);
        gemu_mapping_remove(c->cart_drop);
        c->cart_rom = c->cart_drop = NULL;
    }
    if (!c->cart_rom && ptr && hi > lo) {
        c->cart_lo = lo;
        c->cart_hi = hi;
        c->cart_rom = gemu_space_map_ram(c->bus, lo, hi - lo, ptr, GEMU_MAP_READONLY, 2);
        c->cart_drop = gemu_space_map(c->bus, lo, hi - lo, &bus_drop, s, 2, 0);
        if (c->cart_rom) gemu_mapping_set_name(c->cart_rom, "cartridge");
    }
    if (c->cart_rom) {
        gemu_mapping_set_ptr(c->cart_rom, ptr);
        if (c->cart_rom->enabled != on) {
            gemu_mapping_enable(c->cart_rom, on);
            gemu_mapping_enable(c->cart_drop, on);
        }
    }
    if (c->axlon_win) {
        if (s->axlon_bank)
            gemu_mapping_set_ptr(c->axlon_win, s->axlon_ram +
                                 (uint32_t)(s->axlon_bank - 1u) * A400_AXLON_BANK_SIZE);
        if (c->axlon_win->enabled != (s->axlon_bank != 0))
            gemu_mapping_enable(c->axlon_win, s->axlon_bank != 0);
    }

    /* GEMU16: the view */
    on = on && c->cart_rom != NULL;
    if (c->view_on && (!on || c->view_lo != lo || c->view_hi != hi)) {
        memcpy(s->mem + c->view_lo, c->ram_under, (size_t)(c->view_hi - c->view_lo));
        c->view_on = false;
    }
    if (on) {
        if (!c->view_on) {
            memcpy(c->ram_under, s->mem + lo, (size_t)(hi - lo));
            c->view_on = true;
            c->view_lo = lo;
            c->view_hi = hi;
            c->view_off = 0xFFFFFFFFuL;
        }
        if (c->view_off != off || c->view_gen != c->cart_gen) {   /* (8 or 16 KB in a segment) */
            memcpy(s->mem + lo, (const uint8_t *)ptr, (size_t)(hi - lo));
            c->view_off = off;
            c->view_gen = c->cart_gen;
        }
    }
    for (unsigned k = 0; k < ATARI400_RAM_MAX / 1024u; k++) {
        uint32_t a = (uint32_t)k * 1024u;
        s->ram_kb[k] = c->view_on && a >= c->view_lo && a < c->view_hi
                     ? c->ram_under + (size_t)(a - c->view_lo) : s->mem + (size_t)a;
    }
    a400_fast_refresh(s);
}

/* The 6502's /NMI (an edge: ANTIC's VBI) and /IRQ (level: POKEY). */
static void cpu_nmi_in(void *ud, int idx, bool level) {
    (void)idx;
    if (level) ((Atari400State *)ud)->cpu.nmi = true;
}
static void cpu_irq_in(void *ud, int idx, bool level) {
    (void)idx;
    ((Atari400State *)ud)->cpu.irq = level;
}
static bool a400_lines_build(Atari400State *s) {
    A400Core *c = s->core;
    return (c->cpu_nmi = gemu_line_in(c->cpu, "nmi", cpu_nmi_in, s, 0)) != NULL &&
           (c->cpu_irq = gemu_line_in(c->cpu, "irq", cpu_irq_in, s, 0)) != NULL &&
           (c->nmi = gemu_line_out(c->antic, "nmi")) != NULL &&
           (c->irq = gemu_line_out(c->pokey, "irq")) != NULL &&
           gemu_line_connect_in(c->nmi, c->cpu_nmi, 0) &&
           gemu_line_connect_in(c->irq, c->cpu_irq, 0);
}
static void a400_irq_update(Atari400State *s) {
    if (s->core && s->core->irq) gemu_line_set(s->core->irq, pokey_irq_asserted(&s->pokey));
}
static void a400_vbi(Atari400State *s) {
    s->antic.nmist |= ANTIC_NMI_VBI;
    if (s->antic.nmien & ANTIC_NMI_VBI) gemu_line_pulse(s->core->nmi);
}

static void a400_sio_return(Atari400State *s, uint8_t status) {
    s->mem[0x0303] = status;               /* DSTATS */
    s->cpu.Y = status;
    s->cpu.P = (uint8_t)((s->cpu.P & ~(MOS6502_P_N | MOS6502_P_Z)) |
                         (status & MOS6502_P_N) |
                         (status == 0 ? MOS6502_P_Z : 0));
    s->cpu.SP++;
    uint8_t lo = a400_read((uint16_t)(0x0100u | s->cpu.SP), s);
    s->cpu.SP++;
    uint8_t hi = a400_read((uint16_t)(0x0100u | s->cpu.SP), s);
    s->cpu.PC = (uint16_t)(((uint16_t)hi << 8) | lo);
    s->cpu.PC++;
    uint32_t c0 = s->cpu.cycle_count;
    s->cpu.cycle_count += 200;             /* keep the trap from being free */
    if (s->cpu.cycle_count < c0) s->cpu.cycle_hi++;
    if (++s->cpu.insn_count == 0) s->cpu.insn_hi++;
}

/* High-level emulation of the 810s at the Atari OS SIO vector ($E459): the
 * request in the OS's device control block, done on the drive's disk, the
 * status back - without pretending a bare Atari 400 contains the drives'
 * electronics.  Disk device $31, units 1-8 (D1: to D8:; an 810's switches
 * only go to 4 - D5: to D8: are third-party drives' numbers, which MyDOS and
 * SpartaDOS use and Atari DOS doesn't).  Commands as the 810's: read 'R',
 * write 'W' / put 'P', status 'S' and format '!'.  Statuses as the OS's:
 * $01 done, $8A timeout (no such drive, or no disk in it), $8B NAK (a
 * command it hasn't), $90 device error (no such sector, write-protected).
 * An empty drive doesn't answer, as a switched-off one: the OS gives up
 * booting from it and starts the cartridge, BASIC or Memo Pad (a real 810
 * with its door open answers, and the OS tries to boot forever). */
static bool a400_sio_trap(Atari400State *s) {
    if (s->cpu.PC != 0xE459u || !a400_any_drive(s)) return false;

    const uint8_t *ram = s->mem;           /* (page 3: always RAM) */
    uint8_t device = ram[0x0300], unit = ram[0x0301];
    uint8_t command = ram[0x0302];
    uint16_t buffer = (uint16_t)(ram[0x0304] | ((uint16_t)ram[0x0305] << 8));
    uint16_t count = (uint16_t)(ram[0x0308] | ((uint16_t)ram[0x0309] << 8));
    uint16_t aux = (uint16_t)(ram[0x030A] | ((uint16_t)ram[0x030B] << 8));
    uint8_t status = 0x01;                 /* complete without error */

    if (device != 0x31 || unit < 1 || unit > MOS_ATARI_MAX_DRIVES ||
        !s->drive[unit - 1].present || !s->drive[unit - 1].data) {
        a400_sio_return(s, 0x8A);          /* device timeout: nothing answers */
        return true;
    }
    A400Drive *dr = &s->drive[unit - 1];
    uint32_t off, len;
    bool fits = (uint32_t)buffer + count <= s->ram_size;

    switch (command) {
    case 0x52:                             /* 'R' - read sector */
        if (!a400_drive_sector(dr, aux, &off, &len) || count < len || !fits) {
            status = 0x90;
            break;
        }
        for (uint32_t i = 0; i < len; i++)
            a400_write((uint16_t)(buffer + i), dr->data[off + i], s);
        break;
    case 0x57:                             /* 'W' - write sector, verified */
    case 0x50:                             /* 'P' - put sector */
        if (dr->readonly || !a400_drive_sector(dr, aux, &off, &len) ||
            count < len || !fits) {
            status = 0x90;
            break;
        }
        for (uint32_t i = 0; i < len; i++)
            dr->data[off + i] = a400_read((uint16_t)(buffer + i), s);
        if (!a400_drive_write_back(dr, off, len)) status = 0x90;
        break;
    case 0x53:                             /* 'S' - drive status */
        if (count < 4 || !fits) {
            status = 0x90;
            break;
        }
        /* command status (motor on; write-protected), the controller's
         * (inverted: no error), the format timeout, and an unused byte */
        a400_write((uint16_t)(buffer + 0u), (uint8_t)(0x10 | (dr->readonly ? 0x08 : 0)), s);
        a400_write((uint16_t)(buffer + 1u), 0xFF, s);
        a400_write((uint16_t)(buffer + 2u), dr->sector_size == 256 ? 0xA0 : 0xE0, s);
        a400_write((uint16_t)(buffer + 3u), 0x00, s);
        break;
    case 0x21:                             /* '!' - format: blank every sector */
        if (dr->readonly || count < 128 || !fits) {
            status = 0x90;
            break;
        }
        for (uint32_t at = 0; at < dr->size; at += 0x8000uL) {   /* (a segment's half at a time) */
            uint32_t k = dr->size - at < 0x8000uL ? dr->size - at : 0x8000uL;
            memset((uint8_t *)(dr->data + at), 0, (size_t)k);
        }
        if (!a400_drive_write_back(dr, 0, dr->size)) status = 0x90;
        for (unsigned i = 0; i < 128; i++)  /* the bad sector list: none ($FFFF) */
            a400_write((uint16_t)(buffer + i), 0xFF, s);
        break;
    default:
        status = 0x8B;                     /* command not implemented */
        break;
    }
    a400_sio_return(s, status);
    return true;
}

/* ── Removable media slots ──────────────────────────────────────────────── */

static const char *a400_floppy_name(const A400Drive *dr) {   /* its slot: floppy0 is D1: */
    static const char *const names[MOS_ATARI_MAX_DRIVES] = {
        "floppy0", "floppy1", "floppy2", "floppy3",
        "floppy4", "floppy5", "floppy6", "floppy7",
    };
    return names[dr->unit - 1];
}

static GemuMediaResult a400_floppy_change(void *ud, const char *arg,
                                          char *err, size_t err_len) {
    A400Drive *dr = ud;
    if (!dr->present) {
        snprintf(err, err_len, "no drive D%d: (device_add atari810,bus=d%d)", dr->unit, dr->unit);
        return GEMU_MEDIA_ERR;
    }
    if (!arg || !arg[0]) {
        snprintf(err, err_len, "missing floppy path");
        return GEMU_MEDIA_ERR;
    }
    /* (the monitor's change: no -drive options; a file that can't be
     * written is write-protected) */
    if (!a400_drive_load(dr, arg, false, false)) {
        snprintf(err, err_len, "failed to load '%s'", arg);
        return GEMU_MEDIA_ERR;
    }
    return GEMU_MEDIA_OK;
}

/* A drive bay (d1-d8): an 810 plugged in (driver "atari810") or out
 * (NULL: its disk goes with it).  The OS sees it the next time it asks. */
static bool a400_bay_plug(void *ud, int arg, const char *driver, char *err, size_t err_len) {
    Atari400State *s = ud;
    A400Drive *dr = &s->drive[arg];
    (void)err; (void)err_len;
    if (!driver) {
        a400_drive_unload(dr);
        GemuMediaDevice *slot = gemu_monitor_find_media(s->monitor, a400_floppy_name(dr));
        if (slot) slot->file[0] = '\0';
    }
    dr->present = driver != NULL;
    return true;
}

static GemuMediaResult a400_floppy_eject(void *ud, char *err, size_t err_len) {
    (void)err; (void)err_len;
    a400_drive_unload(ud);
    return GEMU_MEDIA_OK;
}

static void a400_floppy_status(void *ud, char *buf, size_t buf_len) {
    const A400Drive *dr = ud;
    if (!dr->present)
        snprintf(buf, buf_len, "D%d: no drive", dr->unit);
    else if (!dr->data)
        snprintf(buf, buf_len, "D%d: no disk", dr->unit);
    else
        snprintf(buf, buf_len, "D%d: %lu sectors, %u bytes/sector%s", dr->unit,
                 (unsigned long)dr->sectors, dr->sector_size,
                 dr->readonly ? ", write-protected" : dr->snapshot ? ", snapshot" : "");
}

static GemuMediaResult a400_cart_change(void *ud, const char *arg,
                                        char *err, size_t err_len) {
    Atari400State *s = ud;
    if (!arg || !arg[0]) {
        snprintf(err, err_len, "missing cartridge path");
        return GEMU_MEDIA_ERR;
    }
    if (!a400_load_cart(s, arg)) {
        snprintf(err, err_len, "failed to load '%s'", arg);
        return GEMU_MEDIA_ERR;
    }
    a400_maps_sync(s);
    return GEMU_MEDIA_OK_RESET;
}

static GemuMediaResult a400_cart_eject(void *ud, char *err, size_t err_len) {
    Atari400State *s = ud;
    (void)err; (void)err_len;
    if (s->cart) hfree(s->cart);
    s->cart = NULL;
    s->cart_base = 0;
    s->cart_size = 0;
    s->cart_type = 0;
    s->cart_enabled = false;
    s->ram_size = a400_installed_ram_size(s);
    a400_maps_sync(s);
    return GEMU_MEDIA_OK_RESET;
}

static void a400_cart_status(void *ud, char *buf, size_t buf_len) {
    const Atari400State *s = ud;
    if (!s->cart_base)
        snprintf(buf, buf_len, "no cartridge");
    else
        snprintf(buf, buf_len, "%uK%s cartridge at $%04X%s",
                 (unsigned)(s->cart_size / 1024u),
                 s->cart_type == 41u || s->cart_type == 42u ? " Maxflash" : "",
                 s->cart_base, s->cart_enabled ? "" : " (disabled)");
}

static bool a400_load_cart(Atari400State *s, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        gemu_err("atari400: cannot open cartridge '%s'\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    uint8_t header[16];
    uint32_t type = 0;
    long payload_size = sz;
    if (sz >= 16 && fread(header, 1, sizeof(header), f) == sizeof(header) &&
        memcmp(header, "CART", 4) == 0) {
        type = ((uint32_t)header[4] << 24) | ((uint32_t)header[5] << 16) |
               ((uint32_t)header[6] << 8) | header[7];
        payload_size -= 16;
    } else {
        rewind(f);
    }
    bool raw = type == 0 &&
               (payload_size == 0x1000 || payload_size == 0x2000 ||
                payload_size == 0x4000);
    bool maxflash = (type == 41u && payload_size == 0x20000L) ||
                    (type == 42u && payload_size == 0x100000L);
    if (!raw && !maxflash) {
        gemu_err("atari400: unsupported cartridge format/type %lu "
                 "(%ld-byte payload; supported: raw 4/8/16K, "
                 "CAR type 41/42)\n", (unsigned long)type, payload_size);
        fclose(f);
        return false;
    }
    uint8_t __huge *image = a400_huge_read(f, (uint32_t)payload_size);
    if (!image) {
        gemu_err("atari400: read error on '%s'\n", path);
        fclose(f);
        return false;
    }
    fclose(f);
    if (s->cart) hfree(s->cart);
    s->cart = image;
    s->cart_size = (uint32_t)payload_size;
    s->cart_type = type;
    s->cart_bank = 0;
    s->cart_enabled = true;
    s->cart_base = maxflash ? 0xA000u :
                   (uint16_t)(0xC000uL - (uint32_t)payload_size);
    if (s->core) s->core->cart_gen++;   /* (the view copies the new one) */
    /* Cartridge overlays RAM; disabling a bank-switched cart reveals it. */
    s->ram_size = a400_installed_ram_size(s);
    gemu_log("atari400: cartridge '%s' (%ldK%s at $%04X)\n", path,
             payload_size / 1024, maxflash ? " Maxflash" : "", s->cart_base);
    return true;
}

static Atari400State *a400_of(GemuDevice *d) { return *(Atari400State **)d->priv; }

static void a400_board_describe(GemuDevice *d, char *buf, size_t len) {
    const Atari400State *s = a400_of(d);
    snprintf(buf, len, "%u KB RAM, frame %llu%s\n"
             "keyboard queue %d, key %s",
             (unsigned)(s->ram_size / 1024), (unsigned long long)s->frame,
             s->wsync ? ", WSYNC held" : "",
             (int)((s->keyq_tail - s->keyq_head + A400_KEYQ_LEN) % A400_KEYQ_LEN),
             s->key_hold_frames ? "down" : "up");
}

static void a400_cpu_describe(GemuDevice *d, char *buf, size_t len) {
    const Mos6502 *c = &a400_of(d)->cpu;
    snprintf(buf, len, "PC %04X  A %02X  X %02X  Y %02X  SP %02X  P %02X\n"
             "cycle %llu, instruction %llu%s%s",
             c->PC, c->A, c->X, c->Y, c->SP, c->P, (unsigned long long)mos6502_cycles(c),
             (unsigned long long)mos6502_insns(c),
             c->nmi ? ", NMI pending" : "", c->irq ? ", /IRQ low" : "");
}

static void a400_antic_describe(GemuDevice *d, char *buf, size_t len) {
    const Antic *a = &a400_of(d)->antic;
    snprintf(buf, len, "line %d of %d, DMACTL %02X, display list %04X, CHBASE %02X\n"
             "NMIEN %02X  NMIST %02X  COLPF %02X %02X %02X %02X  COLBK %02X  PRIOR %02X",
             a->scanline, a->lines_total, a->dmactl, a->dlist, a->chbase, a->nmien, a->nmist,
             a->colpf[0], a->colpf[1], a->colpf[2], a->colpf[3], a->colbk, a->prior);
}

static void a400_pokey_describe(GemuDevice *d, char *buf, size_t len) {
    const Pokey *p = &a400_of(d)->pokey;
    snprintf(buf, len, "IRQEN %02X, pending %02X, SKCTL %02X, SKSTAT %02X, KBCODE %02X\n"
             "AUDF %02X %02X %02X %02X  AUDC %02X %02X %02X %02X  AUDCTL %02X (not played)",
             p->irqen, p->irq_pending, p->skctl, p->skstat, p->kbcode,
             p->audf[0], p->audf[1], p->audf[2], p->audf[3],
             p->audc[0], p->audc[1], p->audc[2], p->audc[3], p->audctl);
}

static void a400_pia_describe(GemuDevice *d, char *buf, size_t len) {
    const Pia6821 *p = &a400_of(d)->pia;
    snprintf(buf, len, "port A %02X (DDR %02X, CR %02X), port B %02X (DDR %02X, CR %02X)",
             p->ora, p->ddra, p->cra, p->orb, p->ddrb, p->crb);
}

static void a400_cart_slot_describe(GemuDevice *d, char *buf, size_t len) {
    const Atari400State *s = a400_of(d);
    char st[96];
    a400_cart_status((void *)s, st, sizeof st);
    if (s->cart_type == 41u || s->cart_type == 42u)
        snprintf(buf, len, "%s, bank %u", st, s->cart_bank);
    else
        snprintf(buf, len, "%s", st);
}

static void a400_axlon_describe(GemuDevice *d, char *buf, size_t len) {
    const Atari400State *s = a400_of(d);
    snprintf(buf, len, "1008 KB in 63 banks; bank %u at $4000%s", s->axlon_bank,
             s->axlon_bank ? "" : " (base RAM)");
}

static void a400_fdd_describe(GemuDevice *d, char *buf, size_t len) {
    const Atari400State *s = a400_of(d);
    size_t at = 0;
    buf[0] = '\0';
    for (int u = 0; u < MOS_ATARI_MAX_DRIVES && at < len; u++) {   /* "D1: ...; D2: ..." */
        char one[96];
        int w;
        if (!s->drive[u].present) continue;
        a400_floppy_status((void *)&s->drive[u], one, sizeof one);
        w = snprintf(buf + at, len - at, "%s%s", at ? "; " : "", one);
        if (w < 0) break;
        at += (size_t)w;
    }
}

/* After a load: the cartridge's and Axlon's windows.  (GEMU16: there's no
 * ARGB frame to work out; POKEY's /IRQ as it is now.) */
static void a400_board_post_load(GemuDevice *d) {
    Atari400State *s = a400_of(d);
    a400_maps_sync(s);
    a400_irq_update(s);
}

/* ── "info": which cartridge is in the slot ── its size, CAR type and base
 * (0 for none).  A state for another is refused. */
static void a400_cart_info_save(void *ud, GemuStateWriter *w) {
    const Atari400State *s = ud;
    gemu_state_write_u32(w, s->cart ? s->cart_size : 0);
    gemu_state_write_u32(w, s->cart ? s->cart_type : 0);
    gemu_state_write_u32(w, s->cart ? s->cart_base : 0);
}
static bool a400_cart_info_check(void *ud, GemuStateReader *r) {
    const Atari400State *s = ud;
    uint32_t size, type, base;
    if (gemu_state_left(r) != 12 || !gemu_state_read_u32(r, &size) ||
        !gemu_state_read_u32(r, &type) || !gemu_state_read_u32(r, &base)) {
        gemu_state_refuse(r, "atari400 cartridge: bad info item");
        return false;
    }
    uint32_t hs = s->cart ? s->cart_size : 0, ht = s->cart ? s->cart_type : 0;
    if (size != hs || type != ht) {
        gemu_state_refuse(r, "atari400 cartridge: the state is for %s%luK (type %lu); the slot "
                          "holds %s%luK (type %lu)", size ? "" : "no cartridge, ",
                          (unsigned long)(size / 1024), (unsigned long)type,
                          hs ? "" : "no cartridge, ", (unsigned long)(hs / 1024),
                          (unsigned long)ht);
        return false;
    }
    return true;
}
static bool a400_cart_info_load(void *ud, GemuStateReader *r) { return a400_cart_info_check(ud, r); }

#define A400_TYPE(var, tname, tdesc, describe_fn) \
    static const GemuDeviceType var = { .name = tname, .desc = tdesc, \
        .size = sizeof(Atari400State *), .describe = describe_fn }
static const GemuDeviceType a400_board_type = {
    .name = "atari400-board", .desc = "Atari 400/800 main board", .size = sizeof(Atari400State *),
    .describe = a400_board_describe, .post_load = a400_board_post_load,
};
A400_TYPE(a400_cpu_type, "mos6502", "MOS 6502 CPU", a400_cpu_describe);
A400_TYPE(a400_antic_type, "antic-gtia", "Atari ANTIC and GTIA (display)", a400_antic_describe);
A400_TYPE(a400_pokey_type, "pokey", "Atari POKEY (keyboard, IRQs, timers, serial)", a400_pokey_describe);
A400_TYPE(a400_pia_type, "pia6821", "Motorola 6820/6821 PIA (joystick ports)", a400_pia_describe);
A400_TYPE(a400_cart_type, "atari400-cart-slot", "Atari 400/800 cartridge slot", a400_cart_slot_describe);
A400_TYPE(a400_axlon_type, "axlon1056", "Axlon RAMPower 1056K banked RAM", a400_axlon_describe);
static const GemuDeviceType a400_fdd_type = {
    .name = "atari810", .desc = "Atari 810 disk drive (SIO, high-level)", .size = sizeof(Atari400State *),
    .describe = a400_fdd_describe, .stateless = true,
};

#define M(dev, field) ok &= GEMU_STATE_MEMBER(dev, "", s, field)
/* The parts' own state.  Not saved: the configuration (cfg, ram_size), the
 * OS ROM, the cartridge and disk images (media: "info" checks the
 * cartridge), the host's input (held_actions, prev_arrow) and the front
 * end.  (GEMU16: ram is ram_kb[]'s 48 KB, GEMU's ram[]; Axlon's ram its
 * 63 banks, GEMU's array of them.) */
static bool a400_parts_state(Atari400State *s) {
    A400Core *c = s->core;
    bool ok = true;
    ok &= gemu_state_add_blocks(c->board, "ram", (void *const *)s->ram_kb, 1024,
                                ATARI400_RAM_MAX / 1024u);
    M(c->board, wsync);
    M(c->board, keyq);
    M(c->board, keyq_head);
    M(c->board, keyq_tail);
    M(c->board, key_hold_frames);
    M(c->board, key_gap_frames);
    M(c->board, frame);
    M(c->board, line);
    M(c->board, line_begun);
    M(c->board, frame_start);
    ok &= gemu_state_add_custom(c->cart, "info", a400_cart_info_save, a400_cart_info_check,
                                a400_cart_info_load, s);
    M(c->cart, cart_bank);
    M(c->cart, cart_enabled);
    if (c->axlon) {
        M(c->axlon, axlon_bank);
        for (unsigned i = 0; i < A400_AXLON_EXT_BANKS; i++)
            c->axlon_blocks[i] = (uint8_t *)(s->axlon_ram + (uint32_t)i * A400_AXLON_BANK_SIZE);
        ok &= gemu_state_add_block_array(c->axlon, "ram", c->axlon_blocks, A400_AXLON_BANK_SIZE,
                                         A400_AXLON_EXT_BANKS);
    }
    return ok;
}
#undef M

static GemuDevice *a400_part(Atari400State *s, const GemuDeviceType *t, const char *name) {
    GemuDevice *d = gemu_device_add(s->core->machine, t, name, NULL, NULL);
    if (d)
        *(Atari400State **)d->priv = s;
    return d;
}

static uint32_t a400_exec_run(void *ud, uint32_t budget);
static uint32_t a400_exec_elapsed(void *ud);
static uint32_t a400_cpu_hz(const Atari400State *s);

/* ── ANTIC's screen (stage T4) ───────────────────────────────────────────────
 * 320×240, ANTIC's frame (lines 8-247).  Device-timed: a frame begins
 * when ANTIC paints one (a400_insn()).  The raw timing describes the beam:
 * 114 CPU cycles a line, four hi-res pixels to a cycle, 320 of the 456
 * shown, the region's lines.  (GEMU16: the colour codes.) */
static void a400_screen_update(void *ud, GemuBitmap *bmp, const GemuRect *clip) {
    const Atari400State *s = ud;
    for (int y = clip->y0; y < clip->y1; y++)
        memcpy(bmp->rows[y], s->antic.rows[y], ANTIC_FB_W);
}

static bool a400_screen_build(Atari400State *s) {
    A400Core *c = s->core;
    if (!(c->screen = gemu_screen_new(c->antic, "screen")) ||
        !gemu_screen_set_size(c->screen, ANTIC_FB_W, ANTIC_FB_H))
        return false;
    gemu_screen_set_aspect(c->screen, 4, 3);
    gemu_screen_set_update(c->screen, a400_screen_update, s);
    gemu_screen_set_palette(c->screen, antic_palette_rgb, 256);
    int htotal = ANTIC_CYCLES_PER_LINE * 4, hbend = (htotal - ANTIC_FB_W) / 2;
    return gemu_screen_set_raw(c->screen, a400_cpu_hz(s) * 4u, htotal, hbend, hbend + ANTIC_FB_W,
                               s->antic.lines_total, ANTIC_FIRST_VISIBLE,
                               ANTIC_FIRST_VISIBLE + ANTIC_FB_H, false);
}

GemuScreen *a400_screen(Atari400State *s) { return s->core ? s->core->screen : NULL; }

static bool a400_core_build(Atari400State *s) {
    A400Core *c = s->core = calloc(1, sizeof *c);
    if (!c || !(c->machine = gemu_machine_new("atari400")))
        return false;
    if (!(c->ram_under = calloc(1, 0x4000u)))
        return false;
    /* -M settings (stage T7): its devices have none, so any is refused */
    static const GemuDeviceType *const set_types[] = { &a400_board_type };
    static char set[1][GEMU_OPTS_ROUTE_LEN], why[512];
    if (!gemu_opts_route(s->cfg->machine_opts, set_types, 1, set, why, sizeof why)) {
        gemu_err("atari400: core machine: %s\n", why);
        return false;
    }
    bool ok = (c->board = a400_part(s, &a400_board_type, "board")) != NULL &&
              (c->cpu = a400_part(s, &a400_cpu_type, "cpu")) != NULL &&
              mos6502_state_add(c->cpu, "", &s->cpu) &&
              (c->antic = a400_part(s, &a400_antic_type, "antic")) != NULL &&
              antic_state_add(c->antic, "", &s->antic) &&
              (c->pokey = a400_part(s, &a400_pokey_type, "pokey")) != NULL &&
              pokey_state_add(c->pokey, "", &s->pokey) &&
              (c->pia = a400_part(s, &a400_pia_type, "pia")) != NULL &&
              pia6821_state_add(c->pia, "", &s->pia) &&
              (c->cart = a400_part(s, &a400_cart_type, "cart")) != NULL;
    if (ok && s->axlon_ram) ok = (c->axlon = a400_part(s, &a400_axlon_type, "axlon")) != NULL;
    if (ok && s->cfg->atari810) ok = (c->fdd = a400_part(s, &a400_fdd_type, "fdd")) != NULL;
    if (ok) {   /* (ram_kb[] before its item: the view's, as it is now) */
        for (unsigned k = 0; k < ATARI400_RAM_MAX / 1024u; k++)
            s->ram_kb[k] = s->mem + (size_t)k * 1024u;
        ok = a400_parts_state(s);
    }
    if (!ok) {   /* before init, which clears the reason (a bad setting, say) */
        gemu_err("atari400: core machine: %s\n", gemu_machine_error(c->machine)[0]
                ? gemu_machine_error(c->machine) : "a device couldn't be added");
        return false;
    }
    bool inited = gemu_machine_init(c->machine);
    static const GemuExecutorOps exec_ops = { a400_exec_run, a400_exec_elapsed };
    ok = ok && inited && a400_bus_build(s) && a400_lines_build(s) &&
         (c->exec = gemu_executor_new(c->cpu, a400_cpu_hz(s), &exec_ops, s)) != NULL &&
         a400_screen_build(s);
    if (!ok || !inited || !gemu_machine_start(c->machine)) {
        gemu_err("atari400: core machine: %s\n", gemu_machine_error(c->machine)[0]
                ? gemu_machine_error(c->machine) : "a device couldn't be added");
        return false;
    }
    gemu_monitor_attach_machine(s->monitor, c->machine, "program");
    return true;
}

static void a400_core_free(Atari400State *s) {
    if (!s->core) return;
    gemu_machine_free(s->core->machine);
    free(s->core->ram_under);
    free(s->core);
    s->core = NULL;
}

/* ── The beam and the 6502 as the machine's executor (stage T3) ─────────────
 * 114 CPU cycles a line, lines_total lines a frame.  A line's start sets
 * VCOUNT's line, raises the VBI on line 248 and ticks POKEY; WSYNC holds
 * the CPU to the line's end; after the last line ANTIC paints the frame.
 * Before T3 this was the run loop's own loop, restarted at line 0 after
 * every stop; now it is machine state (line, line_begun, frame_start) and a
 * run carries on where the last one stopped.  The monitor's step goes
 * through the same instruction, so it clocks the beam too (before, it
 * didn't: no VBI, no POKEY ticks while stepping). */
static uint64_t a400_cycles(const Atari400State *s) { return mos6502_cycles(&s->cpu); }

static void a400_set_cycles(Atari400State *s, uint64_t n) {
    s->cpu.cycle_count = (uint32_t)n;
    s->cpu.cycle_hi = (uint32_t)(n >> 32);
}

static void a400_line_begin(Atari400State *s) {
    if (s->line_begun) return;
    s->line_begun = true;
    s->antic.scanline = s->line;
    if (s->line == ANTIC_VBI_LINE) a400_vbi(s);
    pokey_tick(&s->pokey);
    a400_irq_update(s);
}

static uint64_t a400_line_end(const Atari400State *s) {
    return s->frame_start + (uint64_t)(s->line + 1) * ANTIC_CYCLES_PER_LINE;
}

/* After an instruction: the lines it finished; true if the frame too. */
static bool a400_lines_done(Atari400State *s) {
    while (a400_cycles(s) >= a400_line_end(s)) {
        s->line_begun = false;
        if (++s->line == s->antic.lines_total) {
            s->line = 0;
            s->frame_start = a400_cycles(s);
            antic_render_frame(&s->antic);
            s->frame++;
            if (s->core->screen) gemu_screen_frame_begin(s->core->screen);
            return true;
        }
        a400_line_begin(s);
    }
    return false;
}

/* One instruction (or an SIO trap) on the beam; true if it finished the
 * frame. */
static bool a400_insn(Atari400State *s) {
    a400_line_begin(s);
    uint64_t end = a400_line_end(s);
    if (!a400_sio_trap(s)) {
        a400_irq_update(s);
        mos6502_step(&s->cpu);
        if (s->wsync) {
            s->wsync = false;
            if (a400_cycles(s) < end) a400_set_cycles(s, end);
        }
    }
    return a400_lines_done(s);
}

/* (GEMU16) The instructions a400_insn() would run from here to the line's
 * end or limit, whichever is first, in one mos6502_run(): it stops before
 * the SIO vector (with a disk in), which a400_insn() then takes, and after
 * a WSYNC write.  True if the frame finished. */
static bool a400_run_line(Atari400State *s, uint64_t limit) {
    a400_line_begin(s);
    uint64_t end = a400_line_end(s), now = a400_cycles(s);
    uint64_t stop = end < limit ? end : limit;
    if (now >= stop) return a400_insn(s);
    a400_irq_update(s);
    s->cpu.trap_pc = 0xE459u;
    s->cpu.trap_on = a400_any_drive(s);
    mos6502_run(&s->cpu, (uint32_t)(stop - now));
    s->cpu.trap_on = false;
    if (s->wsync) {
        s->wsync = false;
        if (a400_cycles(s) < end) a400_set_cycles(s, end);
    } else if (s->cpu.PC == 0xE459u && a400_any_drive(s) && a400_cycles(s) < stop) {
        return a400_insn(s);               /* (the trap) */
    }
    return a400_lines_done(s);
}

static uint32_t a400_exec_run(void *ud, uint32_t budget) {
    Atari400State *s = ud;
    A400Core *c = s->core;
    (void)budget;
    uint64_t start = c->run_start = a400_cycles(s);
    a400_fast_refresh(s);   /* watchpoints set meanwhile count from here */
    /* asked once a run: the monitor's commands come between runs */
    const bool exec_bp = gemu_monitor_has_exec_breakpoints(s->monitor);
    const uint32_t want = gemu_executor_budget(c->exec);
    /* (GEMU16: a whole line at a time only with nothing to stop it; a
     * watchpoint's hit pauses the monitor, seen after the instruction) */
    if (exec_bp || gemu_monitor_has_mem_breakpoints(s->monitor) ||
        gemu_monitor_is_paused(s->monitor)) {
        while (a400_cycles(s) - start < want) {
            a400_line_begin(s);
            if (exec_bp && gemu_monitor_check_exec(s->monitor, s->cpu.PC)) { c->stopped = true; break; }
            bool done = a400_insn(s);
            if (gemu_monitor_is_paused(s->monitor)) { c->stopped = true; break; }
            if (done) { c->frame_done = true; break; }
        }
    } else {
        while (a400_cycles(s) - start < want)
            if (a400_run_line(s, start + want)) { c->frame_done = true; break; }
    }
    if (c->stopped || c->frame_done)
        gemu_machine_stop(c->machine);
    return (uint32_t)(a400_cycles(s) - start);
}

static uint32_t a400_exec_elapsed(void *ud) {
    Atari400State *s = ud;
    return (uint32_t)(a400_cycles(s) - s->core->run_start);
}

static uint32_t a400_cpu_hz(const Atari400State *s) {
    return s->cfg->is_pal ? (uint32_t)ATARI400_CPU_HZ_PAL : (uint32_t)ATARI400_CPU_HZ_NTSC;
}

/* Run until the frame is painted or something stops the machine. */
static void a400_run_frame(Atari400State *s) {
    A400Core *c = s->core;
    c->stopped = c->frame_done = false;
    uint64_t cycles = (uint64_t)s->antic.lines_total * ANTIC_CYCLES_PER_LINE + 1u;
    while (!c->frame_done && !c->stopped)
        gemu_machine_run_until(c->machine, gemu_machine_time(c->machine) +
                               gemu_clocks(a400_cpu_hz(s), cycles));
}

/* ── Create / destroy ───────────────────────────────────────────────────── */

/* ── Input port: device_add / device_del keyboard ────────────────────────
 * The host keyboard typing on the Atari's (-device keyboard); the machine
 * checks cfg->generic_keyboard as it runs.  The joystick port is always
 * wired. */

static const GemuDevDesc a400_keyboard_devs[] = {
    { "keyboard", "Generic QWERTY keyboard" },
    { NULL, NULL },
};

static bool a400_keyboard_plug(void *ud, int arg, const char *driver, char *err, size_t err_len) {
    Atari400State *s = ud;
    (void)arg; (void)err; (void)err_len;
    ((MosConfig *)s->cfg)->generic_keyboard = driver != NULL;   /* the setup's */
    return true;
}

static void a400_keyboard_register(Atari400State *s) {
    GemuInputPort port;
    memset(&port, 0, sizeof port);
    port.name = "keyboard";
    port.label = "Keyboard";
    port.drivers = a400_keyboard_devs;
    port.ud = s;
    port.plug = a400_keyboard_plug;
    snprintf(port.driver, sizeof port.driver, "%s", s->cfg->generic_keyboard ? "keyboard" : "");
    gemu_monitor_register_input_port(s->monitor, &port);
}

static void a400_free_parts(Atari400State *s) {
    antic_free(&s->antic);
    a400_drives_free(s);
    if (s->cart) hfree(s->cart);
    if (s->axlon_ram) hfree(s->axlon_ram);
    if (s->mem) hfree(s->mem);
    free(s);
}

Atari400State *atari400_create(const MosConfig *cfg) {
    Atari400State *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->cfg = cfg;

    /* GEMU16: the CPU's view, from a segment's start */
    s->mem = halloc(0x10000L, 1);
    if (!s->mem) {          /* (the C heap may be keeping what was freed) */
        _heapshrink();
        s->mem = halloc(0x10000L, 1);
    }
    if (!s->mem || FP_OFF(s->mem) || !antic_alloc(&s->antic)) {
        gemu_err("atari400: out of memory\n");
        a400_free_parts(s);
        return NULL;
    }
    for (unsigned p = 0; p < 256; p++) memset(s->mem + (p << 8), 0, 256);
    s->os_rom = s->mem + 0xD800u;

    s->ram_size = a400_installed_ram_size(s);
    if (cfg->axlon1056) {
        uint32_t n = (uint32_t)A400_AXLON_EXT_BANKS * A400_AXLON_BANK_SIZE;
        s->axlon_ram = halloc((long)n, 1);
        if (!s->axlon_ram) { _heapshrink(); s->axlon_ram = halloc((long)n, 1); }
        if (!s->axlon_ram || FP_OFF(s->axlon_ram)) {
            gemu_err("atari400: out of memory for the Axlon banks\n");
            a400_free_parts(s);
            return NULL;
        }
        for (uint32_t at = 0; at < n; at += 0x8000uL)   /* (the last segment is 48K) */
            memset((uint8_t *)(s->axlon_ram + at), 0, n - at < 0x8000uL ? (size_t)(n - at) : 0x8000u);
        gemu_log("atari400: Axlon 1056K expansion (48K base + 63 x 16K banks)\n");
    }

    bool have_os = false;
    for (int i = 0; i < cfg->n_roms; i++) {
        uint32_t addr = cfg->roms[i].addr;
        if (!a400_load_file_at(s, cfg->roms[i].path, addr)) {
            a400_free_parts(s);
            return NULL;
        }
        if (addr >= 0xD800u) have_os = true;
    }
    if (!have_os) {
        gemu_err("atari400: missing OS ROMs - use -rom roms/a400.zip\n");
        a400_free_parts(s);
        return NULL;
    }
    if (cfg->cart_path && !a400_load_cart(s, cfg->cart_path)) {
        a400_free_parts(s);
        return NULL;
    }
    /* The 810s at start: D1:, and up to D8: with -device atari810 given
     * more than once or a disk for a later drive (the setup's atari_drives) */
    int n_drives = !cfg->atari810 ? 0 : cfg->atari_drives > 0 ? cfg->atari_drives : 1;
    for (int u = 0; u < MOS_ATARI_MAX_DRIVES; u++) {
        A400Drive *dr = &s->drive[u];
        dr->s = s;
        dr->unit = u + 1;
        dr->present = u < n_drives;
        if (dr->present && cfg->atari_disk[u].path &&
            !a400_drive_load(dr, cfg->atari_disk[u].path,
                             cfg->atari_disk[u].readonly, cfg->atari_disk[u].snapshot)) {
            a400_free_parts(s);
            return NULL;
        }
    }

    antic_init(&s->antic, a400_read, s, cfg->is_pal);
    pokey_init(&s->pokey);
    pia6821_init(&s->pia);

    mos6502_init(&s->cpu);
    s->cpu.mem_read  = a400_cpu_read;
    s->cpu.mem_write = a400_cpu_write;
    s->cpu.mem_ud    = s;
    s->cpu.mem       = s->mem;
    mos_cpu_apply(&s->cpu, cfg->cpu);

    s->monitor = gemu_monitor_create();
    if (!s->monitor) {
        a400_free_parts(s);
        return NULL;
    }
    GemuMonitor *mon = s->monitor;
    gemu_monitor_set_cpu_state_cb(mon, a400_cpu_state, s);
    gemu_monitor_set_screendump_cb(mon, a400_screendump, s);
    gemu_monitor_bind(mon, "sendkey", a400_cmd_sendkey, s);
    {
        GemuMonMemory mm;
        memset(&mm, 0, sizeof mm);
        mm.read = a400_mon_read;
        mm.write = a400_mon_write;
        mm.ud = s;
        mm.addr_bits = 16;
        mm.big_endian = false;
        gemu_monitor_set_memory(mon, &mm);
    }

    /* The SIO bus's drive bays d1-d8 (device_add atari810,bus=d5; Blocks >
     * Add drive...), each with its drive's media slot, by -drive's names
     * (floppy0 is D1:; the menus leave out an empty bay's) */
    {
        static const char *const bay_names[MOS_ATARI_MAX_DRIVES] = {
            "d1", "d2", "d3", "d4", "d5", "d6", "d7", "d8",
        };
        static const char *const bay_labels[MOS_ATARI_MAX_DRIVES] = {
            "D1:", "D2:", "D3:", "D4:", "D5:", "D6:", "D7:", "D8:",
        };
        static const GemuDevDesc bay_devs[] = {
            { "atari810", "Atari 810 floppy disk drive" }, { NULL, NULL },
        };
        for (int u = 0; u < MOS_ATARI_MAX_DRIVES; u++) {
            GemuInputPort bay;
            GemuMediaDevice floppy_dev;
            memset(&bay, 0, sizeof bay);
            bay.name = bay_names[u];
            bay.label = bay_labels[u];
            bay.drivers = bay_devs;
            bay.ud = s;
            bay.arg = u;
            bay.plug = a400_bay_plug;
            bay.storage = true;
            bay.media = a400_floppy_name(&s->drive[u]);
            snprintf(bay.driver, sizeof bay.driver, "%s", s->drive[u].present ? "atari810" : "");
            gemu_monitor_register_input_port(mon, &bay);
            memset(&floppy_dev, 0, sizeof floppy_dev);
            floppy_dev.name = a400_floppy_name(&s->drive[u]);
            floppy_dev.kind = "atari810";
            floppy_dev.ud = &s->drive[u];
            floppy_dev.change = a400_floppy_change;
            floppy_dev.eject = a400_floppy_eject;
            floppy_dev.status = a400_floppy_status;
            if (s->drive[u].data && cfg->atari_disk[u].path)
                snprintf(floppy_dev.file, sizeof(floppy_dev.file), "%s", cfg->atari_disk[u].path);
            gemu_monitor_register_media(mon, &floppy_dev);
        }
    }

    GemuMediaDevice cart_dev;
    memset(&cart_dev, 0, sizeof cart_dev);
    cart_dev.name = "cartridge";
    cart_dev.kind = "cartridge";
    cart_dev.ud = s;
    cart_dev.change = a400_cart_change;
    cart_dev.eject = a400_cart_eject;
    cart_dev.status = a400_cart_status;
    if (cfg->cart_path)
        snprintf(cart_dev.file, sizeof(cart_dev.file), "%s", cfg->cart_path);
    gemu_monitor_register_media(mon, &cart_dev);
    a400_keyboard_register(s);

    {
        GemuDisplayConfig dc;
        memset(&dc, 0, sizeof dc);
        dc.fb_width    = ANTIC_FB_W;
        dc.fb_height   = ANTIC_FB_H;
        dc.scale       = cfg->display_scale;
        dc.actions     = a400_actions;
        dc.n_actions   = A400_NUM_ACTIONS;
        dc.ini_section = "atari400";
        dc.no_menu     = true;               /* (a keyboard machine: Esc its own) */
        s->display = gemu_display_create(cfg->display_type, &dc);
        if (s->display) {
            gemu_display_set_monitor(s->display, mon);
            gemu_monitor_set_input_reset_cb(mon, gemu_display_reset_input_bindings_ud, s->display);
        }
    }

    if (!a400_core_build(s)) {   /* the bus first: reset reads the vector */
        atari400_destroy(s);
        return NULL;
    }
    a400_reset(s);
    s->frame_start = a400_cycles(s);   /* frame 0 begins after the reset */
    return s;
}

void atari400_destroy(Atari400State *s) {
    if (!s) return;
    a400_core_free(s);
    gemu_monitor_destroy(s->monitor);
    gemu_display_destroy(s->display);
    a400_free_parts(s);
}

/* ── Run loop ───────────────────────────────────────────────────────────── */

void atari400_run(Atari400State *s, const MosConfig *cfg) {
    gemu_monitor_start(s->monitor);

    bool quit = false;
    while (!quit) {
        if (s->display) {
            s->held_actions = gemu_display_poll(s->display);
            if (gemu_display_should_quit(s->display)) break;
            if (gemu_display_reset_requested(s->display)) {
                gemu_display_clear_flags(s->display);
                a400_reset(s);
            }
            uint32_t cp;
            while ((cp = gemu_display_pop_raw_key(s->display)) != 0) {
                if (!s->cfg->generic_keyboard) continue;
                a400_queue_char(s, cp);
            }
            if (s->cfg->generic_keyboard)
                a400_poll_cursor_keys(s);
            if (s->cfg->generic_keyboard &&
                (gemu_display_last_pressed(s->display) & GEMU_ACTION(A400_ACT_BREAK))) {
                pokey_break_key(&s->pokey);
                a400_irq_update(s);
            }
        }

        GemuMonCmd cmd;
        while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
            if (cmd == GEMU_MON_QUIT) {
                if (cfg->no_shutdown) gemu_monitor_shutdown_or_pause(s->monitor, true);
                else { quit = true; break; }
            } else if (cmd == GEMU_MON_RESET) {
                a400_reset(s);
            } else if (cmd == GEMU_MON_STEP) {
                a400_fast_refresh(s);
                for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                    a400_insn(s);
                antic_render_frame(&s->antic);   /* the window follows stepping */
            }
        }
        if (quit) break;
        if (s->display)
            gemu_display_set_paused(s->display, gemu_monitor_is_paused(s->monitor));

        a400_key_pump(s);

        bool paused = gemu_monitor_is_paused(s->monitor);
        if (!paused) {
            a400_run_frame(s);
            if (s->core->stopped)
                antic_render_frame(&s->antic);   /* the window shows where it stopped */
        }

        if (s->display)
            gemu_display_render_indexed_rows(s->display, (const uint8_t *const *)s->antic.rows,
                                             antic_palette_rgb, 0xFFu, ANTIC_FB_W, ANTIC_FB_H);

        /* Pace to the machine's time (the CPU's cycles at its clock);
         * after a pause, start over. */
        if (paused) {
            gemu_machine_pace_reset(s->core->machine);
            if (s->display) gemu_display_wait(s->display);   /* (GEMU: 16 ms) */
            else gemu_sleep_ms(16);
        } else {
            gemu_machine_pace(s->core->machine, 0);
        }
    }

    gemu_monitor_stop(s->monitor);
    gemu_log("atari400: %llu frames, %llu cpu cycles\n",
             (unsigned long long)s->frame, (unsigned long long)a400_cycles(s));
}
