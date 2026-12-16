/* Atari 2600 bus with a lazily-run TIA - see a2600_bus.h.  (GEMU's
 * a2600_bus.c.  GEMU16: the data bus is the CPU's data_bus, which its
 * direct[] reads keep too; the space's decode is cached a page at a time
 * (GemuSpaceCache, GEMU's 64-byte slots); the fast schemes' ROM is read
 * from a copy of the bank in view.) */
#include "a2600_bus.h"
#include "a2600_core.h"
#include <string.h>
#include "gemu/monitor.h"

enum { FAST_NONE, FAST_PLAIN, FAST_BANKED };

#define VIEW_NONE  0xFFFFu   /* view holds nothing yet */
#define VIEW_PLAIN 0xFFFEu   /* view holds the 2K/4K ROM */

void a26_bus_sync(Atari2600State *s) {
    tia_run(&s->tia, a26_cycles(s) * 3u);
}

/* Cartridge fast paths, with the same results as a26_cart_read: plain
 * 2K/4K ROMs, and F8/F6/F4 (no Superchip) outside the hotspot area.  These
 * schemes don't snoop the bus, and only the Supercharger counts distinct
 * addresses, so both are skipped for them. */
static void pick_fast_path(Atari2600State *s) {
    const A2600Cart *c = &s->cart;
    s->bus_fast = FAST_NONE;
    if (!c->rom) return;
    if ((c->type == A26_CART_2K || c->type == A26_CART_4K) &&
        (c->rom_size == 2048 || c->rom_size == 4096)) {
        s->bus_fast = FAST_PLAIN;
        s->bus_fast_mask = (uint16_t)(c->rom_size - 1u);
    } else if ((c->type == A26_CART_F8 || c->type == A26_CART_F6 || c->type == A26_CART_F4) &&
               !c->sc) {
        s->bus_fast = FAST_BANKED;
    }
}

static void bus_access(Atari2600State *s, uint16_t addr) {
    if (addr != s->last_addr) { s->cart.distinct++; s->last_addr = addr; }
}

/* ── The bus as a core space (stage T2) ──────────────────────────────────────
 * "program", 13 bits.  Below $1000 the chips decode A7 and A9 only:
 * mirror(0, $1000, $02FF) folds every address there onto $000-$2FF, where
 * the TIA sits at $000-$07F and $200-$27F (A7 = 0), the RIOT's RAM at
 * $080-$0FF and its ports and timer at $280-$2FF.  The cartridge has
 * $1000-$1FFF; for the fast schemes (as pick_fast_path() chose them) its ROM
 * is also plain read-only memory on top: all of it for 2K/4K, the current
 * bank but for the hotspot page for F8/F6/F4.  The bus-wide work stays in
 * the CPU's read and write below, as before: the data bus, the count of
 * distinct addresses (the Supercharger's timing), the schemes that watch
 * every access (a26_cart_snoop) and the monitor's watchpoints. */

static uint8_t bus_tia_r(void *ud, uint32_t off) {
    Atari2600State *s = ud;
    a26_bus_sync(s);
    return tia_read(&s->tia, (uint16_t)off, s->cpu.data_bus);
}
static void bus_tia_w(void *ud, uint32_t off, uint8_t v) {
    Atari2600State *s = ud;
    a26_bus_sync(s);
    s->wsync |= tia_write(&s->tia, (uint16_t)off, v);
}
static bool bus_tia_peek(void *ud, uint32_t off, uint8_t *v) {
    *v = tia_peek(&((Atari2600State *)ud)->tia, (uint16_t)off);
    return true;
}
static uint8_t bus_riot_r(void *ud, uint32_t off) {
    Atari2600State *s = ud;
    return m6532_read(&s->riot, (uint16_t)(0x280u + off), a26_cycles(s));
}
static void bus_riot_w(void *ud, uint32_t off, uint8_t v) {
    Atari2600State *s = ud;
    m6532_write(&s->riot, (uint16_t)(0x280u + off), v, a26_cycles(s));
}
static bool bus_riot_peek(void *ud, uint32_t off, uint8_t *v) {
    Atari2600State *s = ud;
    *v = m6532_peek(&s->riot, (uint16_t)(0x280u + off), a26_cycles(s));
    return true;
}

/* An F8/F6/F4 bank switch: the ROM window follows, and the CPU's own reads. */
static void bank_moved(Atari2600State *s) {
    A26Core *c = s->core;
    if (s->bus_fast == FAST_BANKED && c->rom_map[0] && c->rom_bank != s->cart.bank[0]) {
        c->rom_bank = s->cart.bank[0];
        gemu_mapping_set_ptr(c->rom_map[0], s->cart.rom + (uint32_t)c->rom_bank * 4096u);
        a26_fast_refresh(s);
    }
}
static uint8_t bus_cart_r(void *ud, uint32_t off) {
    Atari2600State *s = ud;
    uint8_t v = a26_cart_read(&s->cart, (uint16_t)(0x1000u + off), s->cpu.data_bus, a26_cycles(s));
    bank_moved(s);
    return v;
}
static void bus_cart_w(void *ud, uint32_t off, uint8_t v) {
    Atari2600State *s = ud;
    a26_cart_write(&s->cart, (uint16_t)(0x1000u + off), v, a26_cycles(s));
    bank_moved(s);
}
static bool bus_cart_peek(void *ud, uint32_t off, uint8_t *v) {
    Atari2600State *s = ud;
    if (!s->cart.rom) return false;
    *v = a26_cart_peek(&s->cart, (uint16_t)(0x1000u + off));
    return true;
}

static const GemuHandlers bus_tia  = { bus_tia_r,  NULL, NULL, bus_tia_w,  NULL, NULL, bus_tia_peek };
static const GemuHandlers bus_riot = { bus_riot_r, NULL, NULL, bus_riot_w, NULL, NULL, bus_riot_peek };
static const GemuHandlers bus_cart = { bus_cart_r, NULL, NULL, bus_cart_w, NULL, NULL, bus_cart_peek };

bool a26_bus_build(Atari2600State *s) {
    A26Core *c = s->core;
    if (!(c->bus = gemu_space_new(c->machine, "program", 13, 8, GEMU_LITTLE_ENDIAN)))
        return false;
    GemuMapping *ram;
    bool ok = gemu_space_mirror(c->bus, 0x0000, 0x1000, 0x02FF) &&
              gemu_space_map(c->bus, 0x000, 0x80, &bus_tia, s, 0, 0) &&
              gemu_space_map(c->bus, 0x200, 0x80, &bus_tia, s, 0, 0) &&
              (ram = gemu_space_map_ram(c->bus, 0x080, 0x80, s->riot.ram, 0, 0)) != NULL &&
              gemu_space_map(c->bus, 0x280, 0x80, &bus_riot, s, 0, 0) &&
              gemu_space_map(c->bus, 0x1000, 0x1000, &bus_cart, s, 0, 0);
    if (ok) gemu_mapping_set_name(ram, "RIOT RAM");
    c->cache.space = c->bus;
    c->view_bank = VIEW_NONE;
    return ok;
}

/* The fast schemes' ROM as plain memory over the cartridge's handler:
 * after power-on (pick_fast_path()) and after a load. */
void a26_maps_sync(Atari2600State *s) {
    A26Core *c = s->core;
    if (!c || !c->bus) return;
    for (int i = 0; i < 2; i++)
        if (c->rom_map[i]) { gemu_mapping_remove(c->rom_map[i]); c->rom_map[i] = NULL; }
    const A2600Cart *k = &s->cart;
    if (s->bus_fast == FAST_PLAIN && k->rom_size == 2048) {
        c->rom_map[0] = gemu_space_map_ram(c->bus, 0x1000, 0x800, k->rom, GEMU_MAP_READONLY, 1);
        c->rom_map[1] = gemu_space_map_ram(c->bus, 0x1800, 0x800, k->rom, GEMU_MAP_READONLY, 1);
    } else if (s->bus_fast == FAST_PLAIN) {
        c->rom_map[0] = gemu_space_map_ram(c->bus, 0x1000, 0x1000, k->rom, GEMU_MAP_READONLY, 1);
    } else if (s->bus_fast == FAST_BANKED) {
        /* all but the last 64 bytes, which hold the hotspots ($1FF4-$1FFB) */
        c->rom_bank = k->bank[0];
        c->rom_map[0] = gemu_space_map_ram(c->bus, 0x1000, 0xFC0, k->rom + (uint32_t)c->rom_bank * 4096u,
                                           GEMU_MAP_READONLY, 1);
    }
    for (int i = 0; i < 2; i++)
        if (c->rom_map[i]) gemu_mapping_set_name(c->rom_map[i], "cartridge ROM");
    c->view_bank = VIEW_NONE;   /* (another cartridge, perhaps) */
    a26_fast_refresh(s);
}

/* As before T2: a fast scheme's ROM is neither counted nor snooped; every
 * other access is counted, and snooped unless the scheme is a fast one. */
static uint8_t a26_read(uint16_t addr, void *ud) {
    Atari2600State *s = ud;
    if (!(s->bus_fast && (addr & 0x1000u))) bus_access(s, addr);
    uint8_t v = gemu_space_cache_read8(&s->core->cache, addr);
    if (!s->bus_fast) a26_cart_snoop(&s->cart, addr, v, false);
    s->bus = v;
    gemu_monitor_check_read(s->monitor, addr);
    return v;
}

static void a26_write(uint16_t addr, uint8_t val, void *ud) {
    Atari2600State *s = ud;
    if (!s->bus_fast) bus_access(s, addr);
    gemu_space_cache_write8(&s->core->cache, addr, val);
    if (!s->bus_fast) a26_cart_snoop(&s->cart, addr, val, true);
    s->bus = val;
    gemu_monitor_check_write(s->monitor, addr);
}

/* The fast schemes' ROM reads as a26_read() does them - the byte, onto the
 * data bus, no access counted, nothing snooped - straight from the ROM
 * (pick_fast_path(), a26_maps_sync()): every page with A12 set but for the
 * banked schemes' last page, which holds the hotspots.  (GEMU16: a copy of
 * the ROM or the bank, at $1000 in view, as direct[] pages; the 6507's
 * mirrors are its 13 address lines, the CPU's addr_mask.)  Not while a
 * watchpoint is set (a26_read() checks each read) or the CPU's reads go
 * elsewhere. */
void a26_fast_refresh(Atari2600State *s) {
    A26Core *c = s->core;
    const A2600Cart *k = &s->cart;
    memset(&s->cpu.direct[0x10], 0, 16);
    if (!c || !c->view || s->bus_fast == FAST_NONE || !k->rom || s->cpu.mem_read != a26_read ||
        gemu_monitor_has_mem_breakpoints(s->monitor))
        return;
    uint16_t want = s->bus_fast == FAST_BANKED ? k->bank[0] : VIEW_PLAIN;
    if (c->view_bank != want) {
        if (s->bus_fast == FAST_PLAIN) {
            for (unsigned off = 0; off < 0x1000u; off += k->rom_size)
                memcpy(c->view + 0x1000u + off, (const uint8_t *)k->rom, (size_t)k->rom_size);
        } else {   /* (a 4K bank: within one of the image's segments) */
            memcpy(c->view + 0x1000u, (const uint8_t *)(k->rom + (uint32_t)want * 4096u), 0xF00u);
        }
        c->view_bank = want;
    }
    for (unsigned p = 0x10; p < 0x20; p++)
        if (s->bus_fast == FAST_PLAIN || (p & 0x0Fu) != 0x0Fu)
            s->cpu.direct[p] = MOS6502_DIRECT_RD;
    s->cpu.mem = c->view;
}

/* Supercharger BIOS hotspot access to the console's RAM. */
static uint8_t ram_peek(void *ud, uint8_t addr) { return ((Atari2600State *)ud)->riot.ram[addr & 0x7Fu]; }
static void    ram_poke(void *ud, uint8_t addr, uint8_t val) { ((Atari2600State *)ud)->riot.ram[addr & 0x7Fu] = val; }

void a26_bus_attach(Atari2600State *s) {
    s->cpu.mem_read  = a26_read;
    s->cpu.mem_write = a26_write;
    s->cpu.mem_ud    = s;
    a26_cart_set_ram_access(ram_peek, ram_poke, s);
}

/* One instruction, then the WSYNC hold: RDY stays low until the TIA
 * reaches the start of the next scanline (the WSYNC write synced it). */
void a26_bus_step(Atari2600State *s) {
    mos6502_step(&s->cpu);
    if (s->wsync) {
        s->wsync = false;
        int left = (TIA_LINE_CLOCKS - s->tia.hctr) % TIA_LINE_CLOCKS;
        uint32_t c0 = s->cpu.cycle_count;
        s->cpu.cycle_count += (uint32_t)(left + 2) / 3u;
        if (s->cpu.cycle_count < c0) s->cpu.cycle_hi++;
    }
    a26_cycles_done(s);
}

/* Power cycle (the console's own Reset is a switch the program reads). */
void a26_bus_power_on(Atari2600State *s) {
    pick_fast_path(s);
    a26_maps_sync(s);
    a26_bus_sync(s);
    tia_reset(&s->tia);
    m6532_reset(&s->riot, a26_cycles(s));
    a26_cart_reset(&s->cart);
    s->wsync = false;
    mos6502_reset(&s->cpu);
    a26_cycles_done(s);
}
