/* The monitor's sessions of tests/vip_core.c, for this port and for GEMU
 * itself (which gives tests/vip_mon_golden.inc): commands typed while the
 * machine runs and stops, and what the monitor says.  A line starting with
 * @ is the test's own: "@vip", "@vis", "@quiet" and "@standin" start a
 * machine (with the monitor ROM: a VIP, with a VP-590; with no sound; the
 * stand-in in RAM, no ROM); "@frames N" runs it for N frames (while not
 * paused); "@crc FILE" reports a file's CRC-32 and removes it, "@rm FILE"
 * removes one (a saved state: the files are this port's own, its memory
 * saved by the page).
 *
 * Before it come vip_script.inc and, from the side including it:
 *   mon_note(text)    what the session itself says (a command's echo)
 *   mon_flush()       a command's done: its output to the report
 *   mon_begin(s)      the monitor up, its output to the report
 *   mon_reset(s)      the monitor's system_reset */

static const char *const mon_script[] = {
    "@vip",
    "help", "help all", "help info", "help x", "help foo",
    "info block", "info breakpoints", "info cpu", "info machine", "info media", "info name",
    "info network", "info roms", "info status", "info vnc", "info qtree", "info mtree",
    "info board", "info vdc", "info tone", "info cpu", "info foo",
    "@frames 3",
    "stop", "info status", "cpu", "info cpu",
    "x /8xb 8000", "x /4xh 8000", "x /2xw 8000", "x /1xg 8000", "x /16c 8000",
    "x /4d 8000", "x /4u 8000", "x /4o 8000", "x 8000 20", "xp 8000", "x 500 8",
    "peek 8000", "peek 8000 40", "poke 0 12 34", "peek 0 4",
    "x program:8000 4", "x io:0 4", "x", "peek", "poke 0", "poke 0 zz",
    "memsave 8000 52 M.BIN", "@crc M.BIN",
    "break 8019", "watch 10", "rwatch 11", "wwatch 12", "info bp",
    "delete 2", "delete 9", "info breakpoints",
    "step", "info cpu", "step 3", "info cpu", "s 0", "s x",
    "cont", "@frames 2", "info status", "info cpu", "delete", "info breakpoints",
    "cont", "@frames 2", "stop",
    "reset keys", "reset x",
    "change", "change tape", "change tape NOFILE.BIN", "eject tape", "eject", "eject foo",
    "flip tape", "info block",
    "device_add help", "device_add", "device_del", "device_add vp601", "info qtree",
    "device_del vp601", "device_add vip-keypad", "device_add foo", "device_add vp601,id=kb",
    "device_add vp601,id=kb2", "device_del kb", "device_add vp601,bus=keypad",
    "device_add vp601,foo=1", "info qtree",
    "set_link a on", "set_link", "set_password vnc x", "set_password",
    "expire_password vnc now", "expire_password",
    "savevm", "savevm S.ST", "@frames 1", "cont", "@frames 5", "stop", "poke 500 aa bb", "x 500 4",
    "loadvm S.ST", "x 500 4", "info cpu", "loadvm NOFILE", "@rm S.ST",
    "screendump", "screendump S.PPM", "@crc S.PPM", "screendump S.PNG", "@crc S.PNG", "screendump s.png", "@crc s.png",
    "symbols", "symbols list", "sym load NOFILE",
    "system_reset", "info cpu", "cont", "@frames 4", "info status",
    "help gamegenie", "gamegenie list", "dip", "foo", "trace 5", "history", "calls", "frame",
    "hexeditor", "key a", "sendkey a", "mouse 1 2", "coin", "q x",
    "@vis",
    "info qtree", "info mtree", "info vis", "@frames 3", "stop", "x f800 8", "x f400 4",
    "poke f800 41", "x f800 2", "screendump S.PPM", "@crc S.PPM", "info status",
    "@quiet",
    "info qtree", "info tone", "wavcapture", "wavcapture W.WAV", "wavcapture W2.WAV",
    "@frames 3", "stopcapture", "stopcapture", "@crc W.WAV",
    "@standin",
    "info qtree", "info roms", "@frames 5", "wavcapture W.WAV", "info tone", "@frames 30",
    "info tone", "stop", "stopcapture", "@crc W.WAV", "cont", "@frames 7", "wavcapture W.WAV",
    "@frames 13", "savevm S.ST", "@frames 9", "loadvm S.ST", "@frames 6", "stopcapture",
    "@crc W.WAV", "info tone", "@rm S.ST",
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

/* The machine's loop, but for the display: the monitor's commands between frames. */
static void mon_poll(RcaVipState *s) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) mon_reset(s);
        else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(s->monitor);
            for (uint32_t i = 0; i < n; i++) vip_step_instruction(s);
        }
    }
}

static RcaConfig mon_cfg;

static RcaVipState *mon_machine(const char *what) {
    mon_cfg = vip_config(strcmp(what, "@vis") ? RCA_VGA_CDP1861 : RCA_VGA_CDP1869, RCA_KEYBOARD_KEYPAD);
    if (strcmp(what, "@quiet")) mon_cfg.sound_hw = RCA_SOUND_PCSPK;
    if (strcmp(what, "@standin")) {
        mon_cfg.roms[0].path = "VIPMON.ROM";
        mon_cfg.roms[0].addr = 0x8000;
        mon_cfg.n_roms = 1;
    }
    RcaVipState *s = rca_vip_create(&mon_cfg);
    CHECK(s);
    if (!strcmp(what, "@standin")) memcpy(s->mem, standin, sizeof standin);
    s->cpu->panic = ignore_panic;
    mon_begin(s);
    return s;
}

static void mon_sessions(void) {
    RcaVipState *s = NULL;
    char o[80];
    write_monitor();
    gemu_monitor_set_machine("vip");
    for (int i = 0; mon_script[i]; i++) {
        const char *l = mon_script[i];
        if (!strcmp(l, "@vip") || !strcmp(l, "@vis") || !strcmp(l, "@quiet") || !strcmp(l, "@standin")) {
            if (s) rca_vip_destroy(s);
            snprintf(o, sizeof o, "=== %s\n", l + 1);
            mon_note(o);
            s = mon_machine(l);
        } else if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                mon_poll(s);
                if (!gemu_monitor_is_paused(s->monitor)) vip_frame(s);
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
    rca_vip_destroy(s);
    remove("VIPMON.ROM");
}
