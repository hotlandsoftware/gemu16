/* The runs of tests/atari400_core.c, for this port and for GEMU itself
 * (which gives tests/atari400_golden.inc): the Atari 400 and 800 on the
 * stand-in OS (atari400_standin.inc) - frames, the CPU, all 48K of RAM,
 * ANTIC's picture, POKEY and the PIA, the Axlon banks, the SIO disk trap
 * and Maxflash cartridges (made here) switched in and out over RAM; the
 * joystick, console keys and keyboard; NTSC and PAL; media changes - then a
 * monitor session.  What each reports is a line (line()) or the monitor's
 * output (mon_note() / mon_flush()).
 *
 * Before it comes machine_atari400.c, and from the side including it:
 *   CHECK(expr), line(text)
 *   A4_CYCLES(s), A4_INSNS(s)   the CPU's counts, 64-bit
 *   A4_RAM(s, a)                RAM byte a (below $C000), GEMU's ram[a]
 *   A4_PX(s, x, y)              ANTIC's colour code at (x, y)
 *   A4_AXLON(s, i)              byte i of the Axlon banks (1-63)
 *   A4_DISPLAY                  a display type for MosConfig (no window)
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)                 expr, with what it prints left out
 */
#include "atari400_standin.inc"

static uint32_t a4_hash(uint32_t h, uint8_t b) {
    return (h ^ b) * 16777619UL;
}

static void a4_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* text: without its CRs (DOS ends a text file's lines CR LF) */
static uint32_t a4_crc(const char *path, long *len, bool text) {
    FILE *f = fopen(path, "rb");
    uint32_t crc = 0xFFFFFFFFUL;
    int ch;
    *len = 0;
    if (!f) return 0;
    while ((ch = fgetc(f)) != EOF) {
        if (text && ch == '\r') continue;
        crc ^= (uint8_t)ch;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
        (*len)++;
    }
    fclose(f);
    return ~crc;
}

static unsigned char a4_buf[8192];

/* standin.py's disk: 720 single-density sectors; sector n holds n and a
 * pattern */
static void a4_write_atr(const char *name) {
    FILE *f = fopen(name, "wb");
    uint32_t paras = 720UL * 128u / 16u;
    unsigned char head[16];
    memset(head, 0, sizeof head);
    head[0] = 0x96;
    head[1] = 0x02;
    head[2] = (unsigned char)(paras & 0xFF);
    head[3] = (unsigned char)((paras >> 8) & 0xFF);
    head[4] = 128;
    head[6] = (unsigned char)((paras >> 16) & 0xFF);
    CHECK(f && fwrite(head, 1, 16, f) == 16);
    for (unsigned n = 1; n <= 720; n++) {
        for (unsigned i = 0; i < 128; i++)
            a4_buf[i] = (unsigned char)(i ? (((n * 7u + i * 3u) ^ (i << 1)) & 0xFF) : (n & 0xFF));
        CHECK(fwrite(a4_buf, 1, 128, f) == 128);
    }
    fclose(f);
}

/* A Maxflash cartridge (CAR type 41, 16 banks of 8K at $A000).  Every bank
 * has the same code: from $A000 (the init the stand-in OS calls) it
 * switches to bank 3 and bank 5, keeping each one's marker ($B000), then
 * runs from RAM ($0680) to switch the cartridge off, write and read the
 * RAM under it ($A123), and switch bank 7 on: what it reads is kept at
 * $0700-$0704.  The rest of each bank is a pattern of its own. */
static const unsigned char a4_mf_code[] = {
    0x8D, 0x03, 0xD5, 0xAD, 0x00, 0xB0, 0x8D, 0x00, 0x07,   /* bank 3: STA $D503 / LDA $B000 / STA $0700 */
    0x8D, 0x05, 0xD5, 0xAD, 0x00, 0xB0, 0x8D, 0x01, 0x07,   /* bank 5 */
    0xA2, 0x00, 0xBD, 0x40, 0xA0, 0x9D, 0x80, 0x06, 0xE8,   /* copy $A040.. to $0680.. */
    0xE0, 0x20, 0xD0, 0xF5,
    0x20, 0x80, 0x06, 0x60,                                 /* JSR $0680 / RTS */
};
static const unsigned char a4_mf_ram[] = {
    0x8D, 0x10, 0xD5,                                       /* STA $D510: off */
    0xA9, 0x77, 0x8D, 0x23, 0xA1, 0xAD, 0x23, 0xA1, 0x8D, 0x02, 0x07,
    0x8D, 0x07, 0xD5,                                       /* STA $D507: bank 7 on */
    0xAD, 0x23, 0xA1, 0x8D, 0x03, 0x07, 0xAD, 0x00, 0xB0, 0x8D, 0x04, 0x07,
    0x60,
};
static void a4_write_maxflash(const char *name) {
    FILE *f = fopen(name, "wb");
    unsigned char head[16];
    memset(head, 0, sizeof head);
    memcpy(head, "CART", 4);
    head[7] = 41;
    CHECK(f && fwrite(head, 1, 16, f) == 16);
    for (unsigned b = 0; b < 16; b++) {
        for (unsigned o = 0; o < 8192u; o++)
            a4_buf[o] = (unsigned char)(((o ^ (o >> 8)) + b * 37u) & 0xFF);
        memcpy(a4_buf, a4_mf_code, sizeof a4_mf_code);
        memcpy(a4_buf + 0x40, a4_mf_ram, sizeof a4_mf_ram);
        memset(a4_buf + 0x1000, (int)b, 0x100);
        a4_buf[0x1FFA] = 0x00; a4_buf[0x1FFB] = 0xA0;       /* start */
        a4_buf[0x1FFC] = 0x00; a4_buf[0x1FFD] = 0x00;       /* present, no options */
        a4_buf[0x1FFE] = 0x00; a4_buf[0x1FFF] = 0xA0;       /* init */
        CHECK(fwrite(a4_buf, 1, 8192, f) == 8192);
    }
    fclose(f);
}

static MosConfig a4_config(uint32_t ram, const char *cart, bool disk, bool axlon) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_ATARI400;
    c.cpu = MOS_CPU_6502;
    c.display_type = A4_DISPLAY;
    c.mem_size = ram;
    c.roms[0].path = "A4OS.ROM";
    c.roms[0].addr = 0xD800;
    c.n_roms = 1;
    c.cart_path = cart;
    c.atari810 = true;
    c.atari_disk[0].path = disk ? "A4DISK.ATR" : NULL;   /* D1: */
    c.axlon1056 = axlon;
    c.generic_keyboard = true;
    return c;
}

static Atari400State *a4_new(MosConfig *c) {
    Atari400State *s;
    QUIET(s = atari400_create(c));
    CHECK(s);
    return s;
}

/* Where the machine is: the beam, the CPU, the RAM, the picture, the
 * chips' interrupts and the banks */
static void a4_report(Atari400State *s, const char *tag) {
    char o[260];
    uint32_t rh = 2166136261UL, ph = 2166136261UL;
    for (uint32_t a = 0; a < 0xC000UL; a++) rh = a4_hash(rh, A4_RAM(s, a));
    for (int y = 0; y < ANTIC_FB_H; y++)
        for (int x = 0; x < ANTIC_FB_W; x++) ph = a4_hash(ph, A4_PX(s, x, y));
    snprintf(o, sizeof o, "%s f%llu l%d c%llu i%llu pc%04X a%02X x%02X y%02X p%02X s%02X "
             "ram%08lX px%08lX nm%02X/%02X irq%02X/%02X kb%02X sk%02X t%04lX,%04lX,%04lX "
             "pia%02X,%02X dl%04X bk%02X ax%u cb%u ce%d w%d q%d/%d h%d g%d",
             tag, (unsigned long long)s->frame, (int)s->antic.scanline,
             (unsigned long long)A4_CYCLES(s), (unsigned long long)A4_INSNS(s),
             s->cpu.PC, s->cpu.A, s->cpu.X, s->cpu.Y, s->cpu.P, s->cpu.SP,
             (unsigned long)rh, (unsigned long)ph, s->antic.nmien, s->antic.nmist,
             s->pokey.irqen, s->pokey.irq_pending, s->pokey.kbcode, s->pokey.skstat,
             (unsigned long)s->pokey.timer_left[0], (unsigned long)s->pokey.timer_left[1],
             (unsigned long)s->pokey.timer_left[2],
             s->pia.cra, s->pia.crb, s->antic.dlist, s->antic.colbk,
             s->axlon_bank, s->cart.bank, s->cart.enabled, s->antic.wsync,
             (int)s->keyq_head, (int)s->keyq_tail, (int)s->key_hold_frames,
             (int)s->key_gap_frames);
    line(o);
}

/* The run loop's frame, without the window: the keys paced, a frame run */
static void a4_frames(Atari400State *s, int n) {
    while (n-- > 0) {
        a400_key_pump(s);
        a400_run_frame(s);
    }
}

/* A run: frames and reports, then the inputs */
static void a4_session(Atari400State *s, const char *name, int input) {
    char t[40];
    static const int at[] = { 1, 2, 5, 12, 30, 60 };
    int done = 0;
    for (int i = 0; i < 6; i++) {
        a4_frames(s, at[i] - done);
        done = at[i];
        snprintf(t, sizeof t, "%s@%d", name, done);
        a4_report(s, t);
    }
    if (!input) return;
    /* the joystick and its button, the console keys */
    s->held_actions = GEMU_ACTION(A400_ACT_UP) | GEMU_ACTION(A400_ACT_FIRE);
    a4_frames(s, 3);
    snprintf(t, sizeof t, "%s:upfire", name);
    a4_report(s, t);
    s->held_actions = GEMU_ACTION(A400_ACT_LEFT) | GEMU_ACTION(A400_ACT_START) |
                      GEMU_ACTION(A400_ACT_OPTION);
    a4_frames(s, 2);
    snprintf(t, sizeof t, "%s:left+start", name);
    a4_report(s, t);
    s->held_actions = 0;
    /* typing: paced keys, then BREAK */
    for (const char *p = "Hi, 2600!\r"; *p; p++) a400_queue_char(s, (uint8_t)*p);
    a4_frames(s, 20);
    snprintf(t, sizeof t, "%s:typing", name);
    a4_report(s, t);
    a4_frames(s, 40);
    snprintf(t, sizeof t, "%s:typed", name);
    a4_report(s, t);
    pokey_break_key(&s->pokey);
    a4_frames(s, 2);
    snprintf(t, sizeof t, "%s:break", name);
    a4_report(s, t);
    /* the reset (the window's, the monitor's) */
    a400_reset(s);
    a4_frames(s, 10);
    snprintf(t, sizeof t, "%s:reset", name);
    a4_report(s, t);
}

static void a4_axlon_report(Atari400State *s) {
    char o[100];
    uint32_t h = 2166136261UL;
    for (uint32_t i = 0; i < (uint32_t)A400_AXLON_EXT_BANKS * A400_AXLON_BANK_SIZE; i += 7)
        h = a4_hash(h, A4_AXLON(s, i));
    snprintf(o, sizeof o, "axlon banks %08lX; $4000 bank 1 %02X, bank 2 %02X",
             (unsigned long)h, A4_AXLON(s, 0), A4_AXLON(s, A400_AXLON_BANK_SIZE));
    line(o);
}

static void a4_maxflash_report(Atari400State *s, const char *tag) {
    char o[120];
    uint8_t v = 0;
    bool got = a400_mon_read(s, 0xA123, &v);
    snprintf(o, sizeof o, "%s: kept %02X %02X %02X %02X %02X, RAM $A123 %02X, read $A123 %d:%02X",
             tag, A4_RAM(s, 0x700), A4_RAM(s, 0x701), A4_RAM(s, 0x702), A4_RAM(s, 0x703),
             A4_RAM(s, 0x704), A4_RAM(s, 0xA123), got, v);
    line(o);
}

static void a4_runs(void) {
    char o[120];
    a4_write("A4OS.ROM", a400_standin_os, sizeof a400_standin_os);
    a4_write("A4CART.ROM", a400_standin_cart, sizeof a400_standin_cart);
    a4_write_atr("A4DISK.ATR");
    a4_write_maxflash("A4MF.CAR");

    /* the 400: 16K, the cartridge, the disk */
    MosConfig c = a4_config(0x4000, "A4CART.ROM", true, false);
    Atari400State *s = a4_new(&c);
    a4_session(s, "400", 1);
    atari400_destroy(s);

    /* the 800 with Axlon's banks */
    c = a4_config(0xC000, "A4CART.ROM", true, true);
    s = a4_new(&c);
    a4_session(s, "800ax", 0);
    a4_axlon_report(s);
    atari400_destroy(s);

    /* no cartridge, no disk */
    c = a4_config(0x4000, NULL, false, false);
    s = a4_new(&c);
    a4_session(s, "400bare", 0);
    atari400_destroy(s);

    /* Maxflash on the 800 (RAM under it) and the 400 (none) */
    c = a4_config(0xC000, "A4MF.CAR", false, false);
    s = a4_new(&c);
    a4_session(s, "800mf", 0);
    a4_maxflash_report(s, "800mf");
    /* the cartridge out, and in: another one */
    char err[100];
    CHECK(a400_cart_media_eject(s, err, sizeof err) == GEMU_MEDIA_OK_RESET);
    a400_reset(s);
    a4_frames(s, 12);
    a4_report(s, "800mf:ejected");
    a4_maxflash_report(s, "800mf:ejected");
    GemuMediaResult r;
    QUIET(r = a400_cart_media_change(s, "A4CART.ROM", err, sizeof err));
    CHECK(r == GEMU_MEDIA_OK_RESET);
    a400_reset(s);
    a4_frames(s, 12);
    a4_report(s, "800mf:changed");
    QUIET(r = a400_cart_media_change(s, "A4MF.CAR", err, sizeof err));
    CHECK(r == GEMU_MEDIA_OK_RESET);
    a400_reset(s);
    a4_frames(s, 12);
    a4_report(s, "800mf:again");
    a4_maxflash_report(s, "800mf:again");
    /* the disk out, and in */
    a400_drive_unload(&s->sio.drive[0]);
    a400_reset(s);
    a4_frames(s, 12);
    a4_report(s, "800mf:nodisk");
    QUIET(r = a400_drive_change(&s->sio.drive[0], "A4DISK.ATR", err, sizeof err));
    CHECK(r == GEMU_MEDIA_OK);
    a400_reset(s);
    a4_frames(s, 12);
    a4_report(s, "800mf:disk");
    atari400_destroy(s);

    c = a4_config(0x4000, "A4MF.CAR", true, false);
    s = a4_new(&c);
    a4_session(s, "400mf", 0);
    a4_maxflash_report(s, "400mf");
    atari400_destroy(s);

    /* PAL: 312 lines */
    c = a4_config(0x4000, "A4CART.ROM", true, false);
    c.is_pal = true;
    s = a4_new(&c);
    a4_session(s, "pal", 0);
    atari400_destroy(s);

    /* 8K of RAM, -start */
    c = a4_config(0x2000, NULL, true, false);
    c.has_start_addr = true;
    c.start_addr = 0xE459;
    s = a4_new(&c);
    a4_session(s, "8k", 0);
    atari400_destroy(s);

    /* what's refused */
    c = a4_config(0x4000, "A4OS.ROM", false, false);
    QUIET(s = atari400_create(&c));
    snprintf(o, sizeof o, "10K cartridge: %s", s ? "taken" : "refused");
    line(o);
    if (s) atari400_destroy(s);
    c = a4_config(0x4000, NULL, false, false);
    c.atari_disk[0].path = "A4OS.ROM";
    QUIET(s = atari400_create(&c));
    snprintf(o, sizeof o, "OS as a disk: %s", s ? "taken" : "refused");
    line(o);
    if (s) atari400_destroy(s);
    c = a4_config(0x4000, NULL, false, false);
    c.n_roms = 0;
    QUIET(s = atari400_create(&c));
    snprintf(o, sizeof o, "no OS: %s", s ? "taken" : "refused");
    line(o);
    if (s) atari400_destroy(s);
}

/* ── Monitor session ─────────────────────────────────────────────────────── */

static const char *const a4mon_script[] = {
    "info qtree", "info cpu", "info mtree", "info status", "@frames 3",
    "x 80 16", "x 2000 40", "x a000 16", "x d800 16", "x d000 16", "x 4000 8", "x bff0 16",
    "disas", "disas e459 4", "poke 600 c", "x 600 2",
    "stop", "info status", "step", "info cpu", "step 10", "info cpu", "cont", "@frames 2",
    "break f000", "@frames 10", "info status", "info cpu", "delete", "cont", "@frames 2",
    "watch 80", "@frames 2", "info status", "delete", "cont", "@frames 1",
    "sendkey Hello", "@frames 40", "x 84 1", "x 2000 40",
    "screendump S.PPM", "@crc S.PPM", "@rm S.PPM",
    "info block", "eject floppy0", "info block", "change floppy0 A4DISK.ATR", "info block",
    "eject cartridge", "info block", "@frames 3", "change cartridge A4MF.CAR", "info block",
    "@frames 5", "x a000 8", "x 700 5",
    "device_del keyboard", "sendkey x", "device_add keyboard", "sendkey x", "@frames 8",
    "x 84 1",
    "system_reset", "info cpu", "@frames 2", "info registers",
    NULL
};

static Atari400State *a4mon_s;

/* The run loop's handling of the monitor's commands, without the window */
static void a4mon_poll(void) {
    Atari400State *s = a4mon_s;
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            a400_reset(s);
        } else if (cmd == GEMU_MON_STEP) {
            a400_fast_refresh(s);
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                a400_insn(s);
            antic_render_frame(&s->antic);
        }
    }
}

static void a4mon_session(void) {
    char o[100];
    MosConfig c = a4_config(0xC000, "A4CART.ROM", true, true);
    gemu_monitor_set_machine("atari800");
    a4mon_s = a4_new(&c);
    mon_begin(a4mon_s->monitor);
    for (int i = 0; a4mon_script[i]; i++) {
        const char *l = a4mon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                a4mon_poll();
                if (!gemu_monitor_is_paused(a4mon_s->monitor)) {
                    a4_frames(a4mon_s, 1);
                    if (a4mon_s->core->stopped) antic_render_frame(&a4mon_s->antic);
                }
            }
            a4mon_poll();
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = a4_crc(l + 5, &len, false);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(a4mon_s->monitor, l));
            a4mon_poll();
        }
        mon_flush();
    }
    a4_report(a4mon_s, "monitor");
    atari400_destroy(a4mon_s);
    a4mon_s = NULL;
}

static void atari400_script(void) {
    a4_runs();
    a4mon_session();
    remove("A4OS.ROM");
    remove("A4CART.ROM");
    remove("A4DISK.ATR");
    remove("A4MF.CAR");
}
