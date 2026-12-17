/* The NES cartridge slot: see nes_cart.h. */
#include "cart/nes_cart_internal.h"
#include "gemu/console.h"
#include "gemu/memory.h"
#include <dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const NesMapper *const mappers[] = {
    &nes_mapper_nrom, &nes_mapper_mmc1, &nes_mapper_uxrom, &nes_mapper_cnrom,
    &nes_mapper_mmc3, &nes_mapper_mmc5, &nes_mapper_axrom, &nes_mapper_mmc2,
    &nes_mapper_vrc6a, &nes_mapper_vrc6b, &nes_mapper_gxrom, &nes_mapper_tqrom,
    &nes_mapper_m28, &nes_mapper_m34, &nes_mapper_m178, &nes_mapper_m228,
    &nes_mapper_mmc4, &nes_mapper_m12, &nes_mapper_m14, &nes_mapper_m37,
    &nes_mapper_txsrom, &nes_mapper_m47, &nes_mapper_nwc,
};

/* The boards with 8 KB of CHR RAM beside CHR ROM */
static bool extra_chr_ram(unsigned mapper) { return mapper == 119 || mapper == 77; }

/* CHR RAM, in 8 KB banks, of the boards that bank it */
static unsigned chr_ram_banks(unsigned mapper) {
    switch (mapper) {
    case 13:                     return 2;   /* CPROM: 16 KB */
    case 6: case 28: case 29: case 30: case 111: return 4;   /* 32 KB */
    case 17:                     return 32;  /* Super Magic Card: 256 KB */
    default:                     return 1;
    }
}

static const NesMapper *find_mapper(unsigned number) {
    for (size_t i = 0; i < sizeof(mappers) / sizeof(mappers[0]); i++)
        if (mappers[i]->number == number) return mappers[i];
    for (int i = 0; nes_boards[i]; i++)
        if (nes_boards[i]->number == number) return nes_boards[i];
    return NULL;
}

bool nes_cart_supported(unsigned mapper) { return find_mapper(mapper) != NULL; }

/* Windows before the board's reset: NROM's layout, CHR straight through. */
static void default_windows(NesCart *c) {
    for (int i = 0; i < 4; i++)
        c->prg_off[i] = (uint32_t)(c->info.prg_banks > 1 ? i : i & 1) * 0x2000u;
    for (int i = 0; i < 8; i++) c->chr_off[i] = (uint32_t)i * 0x400u;
    c->chr_wmask = c->chr_is_ram ? 0xFFu : 0u;
}

/* GEMU16: n bytes of a huge image into a huge block, 32 KB at a time (a
 * piece of either may not cross a segment's end otherwise) */
static void huge_copy(uint8_t __huge *to, const uint8_t __huge *from, uint32_t n) {
    while (n) {
        size_t k = n > 0x8000uL ? 0x8000u : (size_t)n;
        /* (both ends must be in one segment for memcpy: split where either
         * crosses) */
        uint16_t room_to = (uint16_t)(0u - FP_OFF(to)), room_from = (uint16_t)(0u - FP_OFF(from));
        if (room_to && k > room_to) k = room_to;
        if (room_from && k > room_from) k = room_from;
        memcpy((uint8_t *)to, (const uint8_t *)from, k);
        to += k; from += k; n -= k;
    }
}

/* NMI, reset and IRQ vectors all in $8000-$FFFF */
static bool has_vectors(const uint8_t __huge *v) {
    return (v[1] & 0x80u) && (v[3] & 0x80u) && (v[5] & 0x80u);
}

bool nes_cart_load_mem(NesCart *c, const uint8_t __huge *data, uint32_t len, const char *name) {
    if (len < 16 || data[0] != 'N' || data[1] != 'E' || data[2] != 'S' || data[3] != 0x1A) {
        gemu_err("nes: '%s' is not a valid iNES file\n", name);
        return false;
    }
    const uint8_t __huge *hdr = data;
    NesCartInfo info;                        /* (GEMU16: no initializer of these) */
    memset(&info, 0, sizeof info);
    info.prg_banks   = hdr[4];
    info.chr_banks   = hdr[5];
    info.mapper      = (uint8_t)((hdr[7] & 0xF0) | (hdr[6] >> 4));
    info.has_battery = (hdr[6] >> 1) & 1;
    bool four_screen = (hdr[6] >> 3) & 1;
    bool vertical    = hdr[6] & 1;
    if      (four_screen) info.mirror = RP2C02_MIRROR_4SCREEN;
    else if (vertical)    info.mirror = RP2C02_MIRROR_VERTICAL;
    else                  info.mirror = RP2C02_MIRROR_HORIZONTAL;
    /* 159's EEPROM keeps its saves whatever the header says */
    if (info.mapper == 159) info.has_battery = true;
    /* UNROM 512: both bits set is four-screen, the four-screen bit alone
     * a one-screen board that switches the page */
    if (info.mapper == 30 && four_screen && !vertical) info.mirror = RP2C02_MIRROR_SINGLE_A;

    const NesMapper *ops = find_mapper(info.mapper);
    if (!ops) {
        gemu_err("nes: mapper %u not supported!\n", info.mapper);
        return false;
    }
    if (info.prg_banks == 0) {
        gemu_err("nes: invalid PRG bank count 0\n");
        return false;
    }
    if ((info.mapper == 0 || info.mapper == 3) && info.prg_banks > 2) {
        gemu_err("nes: %s requires 1 or 2 PRG banks, got %u\n",
                info.mapper ? "CNROM" : "NROM", info.prg_banks);
        return false;
    }

    /* The optional 512-byte trainer, loaded at $7000 below */
    bool trainer = (hdr[6] >> 2) & 1;
    uint32_t data_start = 16u + (trainer ? 512u : 0u);
    if (trainer && len < data_start) {
        gemu_err("nes: '%s' is cut short in its trainer\n", name);
        return false;
    }
    long data_len = (long)len - (long)data_start;

    /* Some dumps claim more than the file holds.  If the stated PRG and
     * whole 8 KB CHR banks fill it, and the PRG ends in 6502 vectors, the
     * CHR count is wrong (Famicom Wars [!]); otherwise, if the stated CHR
     * and whole 16 KB PRG banks fill it, the PRG count. */
    long chr_len  = (long)info.chr_banks * 0x2000;
    long prg_len  = (long)info.prg_banks * 0x4000;
    long chr_have = data_len - prg_len;
    if (chr_have >= 0 && chr_have < chr_len && chr_have % 0x2000 == 0 &&
        has_vectors(data + data_start + prg_len - 6)) {
        gemu_err("nes: header says %ux8KB CHR but the file has %ld; using the file\n",
                info.chr_banks, chr_have / 0x2000);
        info.chr_banks = (uint8_t)(chr_have / 0x2000);
        chr_len = chr_have;
    }
    long prg_have = data_len - chr_len;
    if (prg_have > 0 && prg_have < prg_len && prg_have % 0x4000 == 0) {
        gemu_err("nes: header says %ux16KB PRG but the file has %ld; using the file\n",
                info.prg_banks, prg_have / 0x4000);
        info.prg_banks = (uint8_t)(prg_have / 0x4000);
    }

    /* (GEMU16: sizes in 32 bits, the parts in huge memory) */
    uint32_t prg_bytes = (uint32_t)info.prg_banks * 0x4000u;
    uint32_t avail = data_len > 0 ? (uint32_t)data_len : 0;
    uint8_t __huge *prg = avail < prg_bytes ? NULL : gemu_huge_alloc(prg_bytes);
    if (!prg) {
        gemu_err("nes: failed to read PRG ROM\n");
        return false;
    }
    huge_copy(prg, data + data_start, prg_bytes);
    avail -= prg_bytes;

    uint8_t __huge *chr;
    bool chr_is_ram;
    if (info.chr_banks > 0) {
        uint32_t chr_bytes = (uint32_t)info.chr_banks * 0x2000u;
        /* TQROM, 77: 8 KB of CHR RAM after the ROM */
        uint32_t extra = extra_chr_ram(info.mapper) ? 0x2000u : 0u;
        chr = avail < chr_bytes ? NULL : gemu_huge_alloc(chr_bytes + extra);
        if (!chr) {
            gemu_err("nes: failed to read CHR ROM\n");
            gemu_huge_free(prg);
            return false;
        }
        huge_copy(chr, data + data_start + prg_bytes, chr_bytes);
        chr_is_ram = false;
    } else {
        /* CHR RAM: 8 KB writable by the PPU, more on boards that bank it */
        unsigned ram_banks = chr_ram_banks(info.mapper);
        chr = gemu_huge_alloc((uint32_t)ram_banks * 0x2000u);
        if (!chr) { gemu_huge_free(prg); return false; }
        chr_is_ram = true;
        info.chr_banks = (uint8_t)ram_banks;
    }
    /* GEMU16: MMC5's PRG-RAM banks 1-7 (GEMU's m.mmc5.prg_ram_hi) */
    uint8_t (*mmc5_ram)[0x2000] = NULL;
    if (ops == &nes_mapper_mmc5) {
        mmc5_ram = calloc(7, 0x2000);
        if (!mmc5_ram) { gemu_huge_free(chr); gemu_huge_free(prg); return false; }
    }

    c->info = info;
    c->ops = ops;
    c->prg = prg;
    c->chr = chr;
    c->mmc5_ram = mmc5_ram;
    c->chr_is_ram = chr_is_ram;
    c->boot_pc = 0;
    c->prg_flash = info.mapper == 111;   /* GTROM: saves are its own flash */
    c->flash_dirty = false;
    c->has_trainer = trainer;
    if (trainer) {
        for (int i = 0; i < 512; i++) c->trainer[i] = data[16 + i];
        nes_cart_restore_trainer(c);
        /* The Front Fareast Magic Card runs it at reset: 6 by JSR $7003,
         * 17 from $7000 (ending in JMP ($FFFC): Megami Tensei II).  Some
         * 17 trainers are a jump table at $7000 (JMP JMP ...) whose init is
         * the second entry (Battle Fleet): those get $7003 too. */
        const uint8_t __huge *t = data + 16;
        bool table = t[0] == 0x4C && t[3] == 0x4C;
        if (info.mapper == 6)  c->boot_pc = 0x7003;
        if (info.mapper == 17) c->boot_pc = table ? 0x7003 : 0x7000;
    }
    default_windows(c);
    gemu_log("nes: loaded '%s' - mapper %u, %ux16KB PRG, %ux8KB CHR%s\n",
           name, info.mapper, info.prg_banks, info.chr_banks,
           chr_is_ram ? " (RAM)" : "");
    return true;
}

bool nes_cart_load(NesCart *c, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { gemu_err("nes: cannot open '%s'\n", path); return false; }
    /* (GEMU16: the file's size first, then all of it into huge memory) */
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    rewind(f);
    uint8_t __huge *buf = len < 0 ? NULL : gemu_huge_read(f, (uint32_t)len);
    fclose(f);
    if (!buf) return false;
    bool ok = nes_cart_load_mem(c, buf, (uint32_t)len, path);
    gemu_huge_free(buf);
    return ok;
}

bool nes_cart_init_vs(NesCart *c, uint8_t __huge *prg32k, uint8_t __huge *chr16k) {
    memset(&c->info, 0, sizeof c->info);     /* (GEMU16: no compound literal) */
    c->info.prg_banks = 2;
    c->info.chr_banks = chr16k ? 2 : 0;
    c->info.mapper = 0;
    c->info.mirror = RP2C02_MIRROR_4SCREEN;
    c->ops = &nes_mapper_vs;
    c->prg = prg32k;
    c->chr = chr16k ? chr16k : gemu_huge_alloc(0x2000);
    if (!c->chr) return false;
    c->chr_is_ram = chr16k == NULL;
    default_windows(c);
    return true;
}

bool nes_cart_init_chr_ram(NesCart *c) {
    memset(&c->info, 0, sizeof c->info);
    c->info.chr_banks = 1;
    c->info.mirror = RP2C02_MIRROR_HORIZONTAL;
    c->ops = &nes_mapper_nrom;
    c->prg = NULL;
    c->chr = gemu_huge_alloc(0x2000);
    if (!c->chr) return false;
    c->chr_is_ram = true;
    default_windows(c);
    return true;
}

void nes_cart_free(NesCart *c) {
    gemu_huge_free(c->prg);
    gemu_huge_free(c->chr);
    c->prg = c->chr = NULL;
    free(c->mmc5_ram);
    c->mmc5_ram = NULL;
    c->chr_is_ram = false;
    c->chr_wmask = 0;
    c->has_trainer = false;
    c->prg_flash = c->flash_dirty = false;
    c->boot_pc = 0;
    c->ops = &nes_mapper_nrom;
    memset(&c->m, 0, sizeof(c->m));
}

void nes_cart_reset(NesCart *c) {
    nes_cart_restore_trainer(c);
    if (c->ops->reset) c->ops->reset(c);
}

void nes_cart_restore_trainer(NesCart *c) {
    if (c->has_trainer) memcpy(c->prg_ram + 0x1000, c->trainer, sizeof c->trainer);
}

bool nes_cart_prg_ram_mapped(const NesCart *c) {
    return c->ops->prg_ram && c->ops->prg_ram(c);
}

uint8_t nes_cart_read(NesCart *c, uint16_t addr, uint8_t bus) {
    uint8_t v;
    if (c->ops->read && c->ops->read(c, addr, &v)) return v;
    if (addr >= 0x6000 && nes_cart_prg_ram_mapped(c)) return *nes_cart_prg_ram_at(c, addr);
    return bus;
}

void nes_cart_write(NesCart *c, uint16_t addr, uint8_t val) {
    if (c->ops->write && c->ops->write(c, addr, val)) return;
    if (addr >= 0x6000 && addr < 0x8000 && nes_cart_prg_ram_mapped(c))
        *nes_cart_prg_ram_at(c, addr) = val;
}

void nes_cart_out(NesCart *c, uint8_t val) {
    if (c->ops->out) c->ops->out(c, val);
}

bool nes_cart_peek(const NesCart *c, uint16_t addr, uint8_t *val) {
    if (addr < 0x6000) return c->ops->peek && c->ops->peek(c, addr, val);
    if (addr < 0x8000) {
        if (!nes_cart_prg_ram_mapped(c)) return false;
        *val = *nes_cart_prg_ram_at((NesCart *)c, addr);
        return true;
    }
    if (!c->prg) return false;
    *val = nes_cart_prg(c, addr);
    return true;
}

uint8_t nes_cart_chr_read(uint16_t addr, void *ud) {
    NesCart *c = ud;
    if (!c->chr) return 0;
    if (c->ops->chr_read) return c->ops->chr_read(c, addr);
    return nc_chr_win(c, addr);
}

void nes_cart_chr_write(uint16_t addr, uint8_t val, void *ud) {
    NesCart *c = ud;
    unsigned w = (addr >> 10) & 7u;
    if ((c->chr_wmask >> w) & 1u) c->chr[c->chr_off[w] + (addr & 0x3FFu)] = val;
}

uint8_t nes_cart_nt_read(uint16_t addr, void *ud) {
    NesCart *c = ud;
    return c->ops->nt_read(c, c->ops->nt_full ? addr : (uint16_t)(addr & 0x2FFFu));
}

void nes_cart_nt_write(uint16_t addr, uint8_t val, void *ud) {
    NesCart *c = ud;
    c->ops->nt_write(c, c->ops->nt_full ? addr : (uint16_t)(addr & 0x2FFFu), val);
}

void nes_cart_scanline(void *ud) {
    NesCart *c = ud;
    c->ops->scanline(c);
}

uint8_t __huge *nes_cart_chr_ram(const NesCart *c, uint32_t *len) {
    if (c->chr && c->chr_is_ram) { *len = (uint32_t)c->info.chr_banks * 0x2000u; return c->chr; }
    if (c->chr && extra_chr_ram(c->info.mapper)) {
        *len = 0x2000u;
        return c->chr + (uint32_t)c->info.chr_banks * 0x2000u;
    }
    *len = 0;
    return NULL;
}

void nes_cart_strip(NesCart *c) {
    c->ops = NULL;
    c->prg = c->chr = NULL;
    c->mmc5_ram = NULL;
    c->ppu = NULL;
    c->irq_changed = NULL;
    c->ud = NULL;
}

void nes_cart_rewire(NesCart *c, const NesCart *live) {
    c->ops = live->ops;
    c->prg = live->prg;
    c->chr = live->chr;
    c->mmc5_ram = live->mmc5_ram;
    c->ppu = live->ppu;
    c->irq_changed = live->irq_changed;
    c->ud = live->ud;
}

void nes_cart_dump(const NesCart *c, char *buf, size_t len) {
    int n = snprintf(buf, len,
        "mapper=%u (%s) irq=%d\n"
        "prg windows ($8000,$A000,$C000,$E000)=%06lX %06lX %06lX %06lX\n"
        "chr windows (1KB x8)=%05lX %05lX %05lX %05lX %05lX %05lX %05lX %05lX ram=%02X\n",
        c->info.mapper, c->ops->name, c->irq,     /* (GEMU16: the offsets are longs) */
        (unsigned long)c->prg_off[0], (unsigned long)c->prg_off[1],
        (unsigned long)c->prg_off[2], (unsigned long)c->prg_off[3],
        (unsigned long)c->chr_off[0], (unsigned long)c->chr_off[1],
        (unsigned long)c->chr_off[2], (unsigned long)c->chr_off[3],
        (unsigned long)c->chr_off[4], (unsigned long)c->chr_off[5],
        (unsigned long)c->chr_off[6], (unsigned long)c->chr_off[7], c->chr_wmask);
    if (n > 0 && (size_t)n < len && c->ops->dump) c->ops->dump(c, buf + n, len - (size_t)n);
}
