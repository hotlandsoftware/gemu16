#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * ANTIC + GTIA - Atari 400/800 display pair, modelled as one unit.
 *
 * ANTIC is a display-list processor: a program in guest RAM (the display
 * list) tells it, row by row, which of 14 character/map modes to fetch and
 * where the screen data lives.  GTIA turns ANTIC's playfield stream into
 * colors (128-color hue/luma palette) and adds player/missile overlays.
 *
 * Scope: frame-based renderer (one full walk of the display list per
 * frame), all 14 playfield modes, narrow/standard/wide playfield widths,
 * character inversion/blank via CHACTL, and the VBI/DLI status plumbing
 * (NMIEN/NMIST/VCOUNT).  Not modelled: player/missile graphics, GTIA
 * modes (PRIOR>>6), horizontal/vertical fine scrolling, mid-frame register
 * changes (DLIs render with frame-start colors), light pen.
 *
 * References: ANTIC (C012296) and GTIA (C014805) data sheets; De Re Atari.
 *
 * (GEMU's vga/mos/antic.h.  GEMU16: the frame is its colour codes only, in
 * rows (rows[y]) in two halves of 120 lines, as a 64 KB segment won't hold
 * it; the ARGB frame is antic_palette_rgb[] of a code wherever it's wanted.
 * Reads without a call are the pages the CPU reads itself (direct, mem).)
 */

#define ANTIC_FB_W 320
#define ANTIC_FB_H 240

#define ANTIC_LINES_NTSC        262
#define ANTIC_LINES_PAL         312
#define ANTIC_CYCLES_PER_LINE   114
#define ANTIC_FIRST_VISIBLE     8     /* framebuffer y0 == scanline 8 */
#define ANTIC_VBI_LINE          248   /* vertical blank NMI scanline */

/* NMIEN / NMIST bits */
#define ANTIC_NMI_DLI 0x80
#define ANTIC_NMI_VBI 0x40
#define ANTIC_NMI_RST 0x20   /* Reset key on the 400/800 console */

typedef uint8_t (*AnticMemRead)(uint16_t addr, void *ud);

typedef struct Antic {
    /* ANTIC registers */
    uint8_t  dmactl, chactl, hscrol, vscrol, pmbase, chbase;
    uint8_t  nmien, nmist;
    uint16_t dlist;
    int      scanline;      /* 0..lines_total-1, advanced by the machine */
    int      lines_total;   /* 262 NTSC / 312 PAL */
    bool     pal;

    /* GTIA registers */
    uint8_t colpm[4], colpf[4], colbk;
    uint8_t prior, gractl, consol_w;
    uint8_t hposp[4], hposm[4], sizep[4], sizem;
    uint8_t grafp[4], grafm;

    AnticMemRead mem;
    void        *mem_ud;

    /* The frame: GTIA colour codes, rows[y] row y (antic_alloc()) */
    uint8_t     *half[2];
    uint8_t     *rows[ANTIC_FB_H];
    /* Optional reads without a call: a page whose direct[] entry has bit 0
     * set is mem's there (the CPU's direct[] and mem, GEMU's fast_rd),
     * and the mem callback isn't called for it. */
    const uint8_t *direct;
    const uint8_t *fast_mem;

    uint16_t warned_modes;  /* bitmask of modes already warned about */
} Antic;

/* 256-entry hue/luma → 0xAARRGGBB table (low luma bit significant). */
extern uint32_t antic_palette_rgb[256];

/* The frame's memory (false: none to be had); antic_free() gives it back.
 * antic_init() and antic_reset() keep it. */
bool antic_alloc(Antic *a);
void antic_free (Antic *a);
void antic_init (Antic *a, AnticMemRead mem, void *mem_ud, bool pal);
void antic_reset(Antic *a);

/* Register access; reg is the low byte of the address ($D4xx / $D0xx).
 * consol_in: CONSOL read value (console keys, active low; 0x07 = none). */
uint8_t antic_reg_read (Antic *a, uint8_t reg);
void    antic_reg_write(Antic *a, uint8_t reg, uint8_t v);
uint8_t gtia_reg_read  (Antic *a, uint8_t reg, uint8_t consol_in,
                        uint8_t trig[4]);
void    gtia_reg_write (Antic *a, uint8_t reg, uint8_t v);

/* Walk the display list once and paint the full frame. */
void antic_render_frame(Antic *a);
