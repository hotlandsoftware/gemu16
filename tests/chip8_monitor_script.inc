/* The monitor's session of tests/chip8_core.c, for this port and for GEMU
 * itself (which gives tests/chip8_mon_golden.inc): as
 * tests/vip_monitor_script.inc ("@run" starts the machine on mon_prog,
 * "@frames N", "@crc FILE", "@rm FILE").  From the side including it:
 * mon_note, mon_flush, mon_begin, and mon_create(path), mon_step(s). */

/* 200: CLS; VA=0 VB=5 I=font '0'; draws, waits on the delay timer, reads
 * keys (tests/chip8_core.c's stand-in) */
static const unsigned char mon_prog[] = {
    0x00, 0xE0, 0x6A, 0x00, 0x6B, 0x05, 0xA0, 0x50, 0xDA, 0xB5, 0x7A, 0x06, 0x3A, 0x3C,
    0x12, 0x14, 0x6A, 0x00, 0x7B, 0x06, 0x60, 0x03, 0xF0, 0x15, 0xF0, 0x18, 0xF1, 0x07,
    0x31, 0x00, 0x12, 0x1A, 0xC2, 0xFF, 0xA3, 0x00, 0xF4, 0x55, 0x63, 0x05, 0xE3, 0x9E,
    0x12, 0x2E, 0xF4, 0x0A, 0x7C, 0x01, 0x3C, 0x20, 0x12, 0x08, 0xF5, 0x0A, 0x6C, 0x00,
    0x00, 0xE0, 0x12, 0x08,
};

static const char *const mon_script[] = {
    "@run",
    "help", "help all", "info qtree", "info mtree", "info cpu", "info roms", "info status",
    "info block", "info media", "info machine", "info board", "info cpu", "@frames 5",
    "stop", "info status", "info cpu", "x 200 8", "x /4xh 200", "x /8d 200", "peek 200 10",
    "poke 300 1 2", "peek 300 4", "x ffe 4", "peek 1000",
    "step", "step 3", "info cpu",
    "break 21a", "watch 300", "info breakpoints", "cont", "@frames 3", "info status", "info cpu",
    "delete", "cont", "@frames 2", "stop",
    "memsave 200 40 M.BIN", "@crc M.BIN", "screendump S.PPM", "@crc S.PPM",
    "screendump s.png", "@crc s.png", "wavcapture W.WAV", "stopcapture",
    "device_add help", "device_del keypad", "change tape X.BIN", "eject tape",
    "savevm S.ST", "poke 300 ff", "loadvm S.ST", "peek 300 2", "@rm S.ST",
    "system_reset", "info cpu", "cont", "@frames 2", "info status",
    "reset keys", "symbols", "flip tape", "info tone",
    NULL
};

static uint32_t mon_crc(const char *path, long *len) {
    static unsigned char buf[512];
    uint32_t crc = 0xFFFFFFFFUL;
    size_t n;
    FILE *f = fopen(path, "rb");
    *len = -1;
    if (!f) return 0;
    *len = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        *len += (long)n;
        for (size_t i = 0; i < n; i++) {
            crc ^= buf[i];
            for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
        }
    }
    fclose(f);
    remove(path);
    return ~crc;
}

/* The machine's loop, but for the display. */
static void mon_poll(Chip8Machine *s) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) chip8_machine_reset(s, s->cfg);
        else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(s->monitor);
            for (uint32_t i = 0; i < n; i++) mon_step(s);
        }
    }
}

static void mon_sessions(void) {
    Chip8Machine *s = NULL;
    char o[80];
    FILE *f = fopen("C8MON.CH8", "wb");
    CHECK(f && fwrite(mon_prog, 1, sizeof mon_prog, f) == sizeof mon_prog);
    fclose(f);
    gemu_monitor_set_machine("chip8");
    for (int i = 0; mon_script[i]; i++) {
        const char *l = mon_script[i];
        if (!strcmp(l, "@run")) {
            mon_note("=== run\n");
            s = mon_create("C8MON.CH8");
            CHECK(s);
            mon_begin(s);
        } else if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                mon_poll(s);
                if (!gemu_monitor_is_paused(s->monitor)) chip8_frame(s, 0);
            }
            mon_poll(s);
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = mon_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(s->monitor, l));
            mon_poll(s);
        }
        mon_flush();
    }
    chip8_machine_destroy(s);
    remove("C8MON.CH8");
}
