/*
 * dos_hw.c - the PC under the DOS programs: the clock, the keyboard, the
 * views and the screen's modes.  See gemu/dos.h.
 */
#include "gemu/dos.h"
#include <conio.h>
#include <dos.h>
#include <i86.h>
#include <stdlib.h>
#include <string.h>

const char *gemu_dos_argv0 = "";

/* ── The clock ───────────────────────────────────────────────────────────────
 * The BIOS counts the PIT's 18.2 Hz ticks at 0040:006C; the PIT's own
 * counter says how far into the tick it is, 1193182 counts a second.  In
 * mode 3, as the BIOS leaves it, the counter goes down twice a tick; mode 2
 * (the same rate) goes down once, so the counter is the time. */

static volatile uint32_t DOSFAR *bios_ticks;
static uint32_t last_ticks, days, last_ms;

uint32_t dos_ms(void) {
    uint32_t t, t2;
    unsigned c;
    do {
        t = *bios_ticks;
        _disable();
        outp(0x43, 0x00);            /* latch counter 0 */
        c = inp(0x40);
        c |= (unsigned)inp(0x40) << 8;
        _enable();
        t2 = *bios_ticks;
    } while (t != t2);                /* (a tick came between: again) */
    if (t < last_ticks) days++;       /* midnight */
    last_ticks = t;
    uint16_t into = (uint16_t)(0u - c);   /* counts since the tick (0: 65536 to go) */
    /* 54.9254 ms a tick: 55 less 1222/16384; 1193.182 counts a millisecond */
    uint32_t ms = days * 86400000ul + t * 55u - t * 1222u / 16384u +
                  (uint32_t)into * 1000u / 1193182ul;
    if ((int32_t)(ms - last_ms) < 0) ms = last_ms;   /* (an interrupt's lateness) */
    last_ms = ms;
    return ms;
}

/* ── The keyboard ────────────────────────────────────────────────────────────
 * INT 9 queues the scan codes (set 1) as they come; dos_key_next makes key
 * events of them, outside the interrupt. */

#define KQ 128u
static volatile uint8_t  kq[KQ];
static volatile unsigned kq_head, kq_tail;
static void (__interrupt __far *old_int9)(void);

static void __interrupt __far kbd_isr(void) {
    uint8_t sc = (uint8_t)inp(0x60);
    uint8_t ack = (uint8_t)inp(0x61);       /* (the XT's acknowledge; the AT ignores it) */
    outp(0x61, ack | 0x80);
    outp(0x61, ack);
    unsigned next = (kq_tail + 1) & (KQ - 1);
    if (next != kq_head) {
        kq[kq_tail] = sc;
        kq_tail = next;
    }
    outp(0x20, 0x20);
}

/* Scan code (set 1, no prefix) to virtual key: the keypad's as with Num
 * Lock on (keypad_vk() turns them into the arrows' with it off). */
static const uint8_t sc_vk[0x59] = {
    0, VK_ESCAPE, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xBD, 0xBB, VK_BACK, VK_TAB,
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xDB, 0xDD, VK_RETURN, VK_CONTROL, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xBA, 0xDE, 0xC0, VK_SHIFT, 0xDC, 'Z', 'X', 'C', 'V',
    'B', 'N', 'M', 0xBC, 0xBE, 0xBF, VK_SHIFT, VK_MULTIPLY, VK_MENU, VK_SPACE, VK_CAPITAL, VK_F1, VK_F2, VK_F3, VK_F4, VK_F5,
    VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_NUMLOCK, VK_SCROLL, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_SUBTRACT, VK_NUMPAD4, VK_NUMPAD5, VK_NUMPAD6, VK_ADD, VK_NUMPAD1,
    VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD0, VK_DECIMAL, 0, 0, 0, VK_F11, VK_F12,
};
/* The characters typed, unshifted and shifted (US), for 0x02..0x39 */
static const char plain[] = "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted[] = "!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

static bool prefix_e0, pause_up;
static unsigned skip_e1;
static bool lshift, rshift, lctrl, rctrl, lalt, ralt, caps, numlock;
static uint8_t down_map[32];          /* 256 keys: scan code, +128 with E0 */

static unsigned keypad_vk(unsigned vk) {
    static const uint8_t nav[] = { VK_INSERT, VK_END, VK_DOWN, VK_NEXT, VK_LEFT, 0x0C,
                                   VK_RIGHT, VK_HOME, VK_UP, VK_PRIOR };
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return nav[vk - VK_NUMPAD0];
    if (vk == VK_DECIMAL) return VK_DELETE;
    return vk;
}

static bool next_scan(uint8_t *sc) {
    if (kq_head == kq_tail) return false;
    *sc = kq[kq_head];
    kq_head = (kq_head + 1) & (KQ - 1);
    return true;
}

bool dos_key_next(DosKeyEvent *ev) {
    uint8_t sc;
    if (pause_up) {                   /* (Pause has no break code: down, then up) */
        pause_up = false;
        memset(ev, 0, sizeof *ev);
        ev->vk = VK_PAUSE;
        ev->key = gemu_key_from_vk(VK_PAUSE, 0);
        return true;
    }
    while (next_scan(&sc)) {
        if (sc == 0xE0) { prefix_e0 = true; continue; }
        if (sc == 0xE1) { skip_e1 = 5; continue; }   /* Pause: E1 1D 45 E1 9D C5 */
        if (skip_e1) {
            if (--skip_e1) continue;
            memset(ev, 0, sizeof *ev);
            ev->vk = VK_PAUSE;
            ev->key = gemu_key_from_vk(VK_PAUSE, 0);
            ev->down = true;
            pause_up = true;
            return true;
        }
        bool e0 = prefix_e0;
        prefix_e0 = false;
        bool down = !(sc & 0x80);
        unsigned code = sc & 0x7F;
        if (e0 && (code == 0x2A || code == 0x36 || code == 0x37 || code == 0x70 || code == 0x60))
            continue;                /* the fake shifts round the gray keys, Print Screen */
        if (code >= sizeof sc_vk) continue;
        unsigned vk = sc_vk[code];
        bool ext = e0;
        if (e0) {
            vk = keypad_vk(vk);      /* the gray arrows, Home... */
            if (code == 0x35) vk = VK_DIVIDE;
        } else if (vk >= VK_NUMPAD0 && vk <= VK_DECIMAL && vk != VK_MULTIPLY && vk != VK_ADD &&
                   vk != VK_SUBTRACT) {
            if (!numlock || lshift || rshift) vk = keypad_vk(vk);
        }
        if (!vk) continue;

        unsigned slot = code + (e0 ? 128u : 0u);
        bool was = (down_map[slot >> 3] >> (slot & 7)) & 1;
        if (down) down_map[slot >> 3] |= (uint8_t)(1u << (slot & 7));
        else down_map[slot >> 3] &= (uint8_t)~(1u << (slot & 7));
        switch (vk) {
        case VK_SHIFT:   if (code == 0x36) rshift = down; else lshift = down; break;
        case VK_CONTROL: if (e0) rctrl = down; else lctrl = down; break;
        case VK_MENU:    if (e0) ralt = down; else lalt = down; break;
        case VK_CAPITAL: if (down && !was) caps = !caps; break;
        case VK_NUMLOCK: if (down && !was) numlock = !numlock; break;
        }

        memset(ev, 0, sizeof *ev);
        ev->vk = vk;
        ev->down = down;
        ev->repeat = down && was;
        ev->key = gemu_key_from_vk(vk, (uint32_t)code << 16 | (ext ? 1ul << 24 : 0));
        if (!down) return true;
        /* the character */
        bool shift = lshift || rshift;
        if (lalt || ralt) {
            /* none: Alt's keys are commands */
        } else if (lctrl || rctrl) {
            if (vk >= 'A' && vk <= 'Z') ev->ch = (uint8_t)(vk - 'A' + 1);
        } else if (e0) {
            if (code == 0x1C) ev->ch = '\r';
            else if (code == 0x35) ev->ch = '/';
            else if (vk == VK_DELETE) ev->ch = 0x7F;
        } else if (code >= 0x02 && code <= 0x39) {
            char c = (shift ? shifted : plain)[code - 0x02];
            if (caps && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            else if (caps && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            ev->ch = (uint8_t)c;
        } else if (code == 0x01) {
            ev->ch = 27;
        } else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
            ev->ch = (uint8_t)('0' + vk - VK_NUMPAD0);
        } else if (vk == VK_DECIMAL) {
            ev->ch = '.';
        } else if (vk == VK_SUBTRACT) {
            ev->ch = '-';
        } else if (vk == VK_ADD) {
            ev->ch = '+';
        } else if (vk == VK_DELETE) {
            ev->ch = 0x7F;
        }
        return true;
    }
    return false;
}

bool dos_key_held(unsigned vk) {
    switch (vk) {
    case VK_SHIFT:   return lshift || rshift;
    case VK_CONTROL: return lctrl || rctrl;
    case VK_MENU:    return lalt || ralt;
    }
    return false;
}

/* ── Idling ──────────────────────────────────────────────────────────────── */

#define MAX_IDLE 8
static void (*idlers[MAX_IDLE])(void);

void dos_idle_add(void (*fn)(void)) {
    for (int i = 0; i < MAX_IDLE; i++)
        if (idlers[i] == fn) return;
    for (int i = 0; i < MAX_IDLE; i++)
        if (!idlers[i]) { idlers[i] = fn; return; }
}

void dos_idle_remove(void (*fn)(void)) {
    for (int i = 0; i < MAX_IDLE; i++)
        if (idlers[i] == fn) idlers[i] = NULL;
}

void dos_idle(void) {
    _enable();       /* (whatever turned them off: the keys come by interrupt) */
    for (int i = 0; i < MAX_IDLE; i++)
        if (idlers[i]) idlers[i]();
}

/* ── Views ───────────────────────────────────────────────────────────────── */

#define MAX_VIEWS 6
static DosView *views[MAX_VIEWS];
static int n_views;
static DosView *shown;

void dos_view_add(DosView *v) {
    if (n_views == MAX_VIEWS) return;
    int at = n_views;
    while (at > 0 && views[at - 1]->order > v->order) {
        views[at] = views[at - 1];
        at--;
    }
    views[at] = v;
    n_views++;
}

void dos_view_remove(DosView *v) {
    for (int i = 0; i < n_views; i++)
        if (views[i] == v) {
            memmove(&views[i], &views[i + 1], (size_t)(n_views - i - 1) * sizeof *views);
            n_views--;
            break;
        }
    if (shown == v) {
        shown = NULL;
        if (n_views) dos_view_show(views[0], views[0]->which);
    }
}

void dos_view_show(DosView *v, int which) {
    if (shown && shown != v && shown->hide) shown->hide(shown);
    shown = v;
    v->which = which;
    v->show(v, which);
}

DosView *dos_view_shown(void) { return shown; }

void dos_view_redraw(void) {
    if (shown) shown->show(shown, shown->which);
}

void dos_pump(void) {
    DosKeyEvent ev;
    dos_idle();
    while (dos_key_next(&ev)) {
        /* Ctrl+Alt+1..N: the views, in order (QEMU's consoles) */
        if (ev.down && ev.vk >= '1' && ev.vk <= '9' && dos_key_held(VK_CONTROL) &&
            dos_key_held(VK_MENU)) {
            int k = (int)(ev.vk - '1');
            for (int i = 0; i < n_views; i++) {
                if (k < views[i]->n) {
                    dos_view_show(views[i], k);
                    break;
                }
                k -= views[i]->n;
            }
            continue;
        }
        if (shown && shown->key) shown->key(shown, &ev);
    }
}

/* ── The screen ──────────────────────────────────────────────────────────── */

static int cur_mode = -1;

static void int10(uint16_t ax, uint16_t bx, uint16_t cx, uint16_t dx) {
    union REGS r;
    memset(&r, 0, sizeof r);
#ifdef __386__
    r.w.ax = ax; r.w.bx = bx; r.w.cx = cx; r.w.dx = dx;
    int386(0x10, &r, &r);
#else
    r.x.ax = ax; r.x.bx = bx; r.x.cx = cx; r.x.dx = dx;
    int86(0x10, &r, &r);
#endif
    _enable();       /* (DOS/32A gives back the BIOS's flags: interrupts off, after a mode set) */
}

void dos_set_mode(int mode) {
    int10((uint16_t)mode, 0, 0, 0);
    cur_mode = mode;
}

int dos_mode(void) { return cur_mode; }

void dos_set_mode_x(void) {
    static const uint16_t crtc[] = {
        0x0D06, 0x3E07, 0x4109, 0xEA10, 0xAC11, 0xDF12, 0x0014, 0xE715, 0x0616, 0xE317,
    };
    dos_set_mode(0x13);
    outpw(0x3C4, 0x0604);            /* chain 4 off: the four planes */
    outpw(0x3C4, 0x0100);            /* (synchronous reset) */
    outp(0x3C2, 0xE3);               /* 25 MHz, 480-line sync */
    outpw(0x3C4, 0x0300);
    outp(0x3D4, 0x11);
    outp(0x3D5, inp(0x3D5) & 0x7F);  /* the CRTC's registers writable */
    for (size_t i = 0; i < sizeof crtc / sizeof *crtc; i++) outpw(0x3D4, crtc[i]);
    outpw(0x3C4, 0x0F02);            /* every plane: clear them */
    uint8_t DOSFAR *vga = DOS_PTR(0xA000, 0);
    for (unsigned i = 0; i < 0x8000u; i++) vga[i] = 0;
    cur_mode = 0x100;
}

void dos_set_dac(int first, int n, const uint32_t *argb) {
    outp(0x3C8, first);
    for (int i = 0; i < n; i++) {
        uint32_t c = argb[i];
        outp(0x3C9, (int)((c >> 18) & 0x3F));
        outp(0x3C9, (int)((c >> 10) & 0x3F));
        outp(0x3C9, (int)((c >> 2) & 0x3F));
    }
}

uint16_t DOSFAR *dos_text_cells(void) { return DOS_PTR(0xB800, 0); }

void dos_text_cursor(int x, int y) {
    if (x < 0 || y < 0) { x = 0; y = DOS_ROWS; }    /* (off the screen: hidden) */
    int10(0x0200, 0, 0, (uint16_t)(y << 8 | x));
}

/* ── Start and end ───────────────────────────────────────────────────────── */

static bool started;

void dos_shutdown(void) {
    if (!started) return;
    started = false;
    for (int i = 0; i < MAX_IDLE; i++) idlers[i] = NULL;
    _dos_setvect(9, old_int9);
    _disable();
    outp(0x43, 0x36);                /* the PIT as the BIOS had it: mode 3 */
    outp(0x40, 0);
    outp(0x40, 0);
    _enable();
    /* the BIOS's shift keys up (it saw them go down, perhaps, not up) */
    volatile uint8_t DOSFAR *flags = DOS_PTR(0x40, 0x17);
    flags[0] &= 0xF0;
    flags[1] &= 0xF0;
    volatile uint8_t DOSFAR *flags3 = DOS_PTR(0x40, 0x96);
    flags3[0] &= 0xF3;               /* (the right Ctrl and Alt) */
    if (cur_mode != 3 && cur_mode != -1) dos_set_mode(3);
}

void dos_init(void) {
    if (started) return;
    started = true;
    bios_ticks = DOS_PTR(0x40, 0x6C);
    volatile uint8_t DOSFAR *flags = DOS_PTR(0x40, 0x17);
    numlock = (flags[0] & 0x20) != 0;
    caps = (flags[0] & 0x40) != 0;
    _disable();
    outp(0x43, 0x34);                /* counter 0, mode 2, the same 65536 */
    outp(0x40, 0);
    outp(0x40, 0);
    _enable();
    old_int9 = _dos_getvect(9);
    _dos_setvect(9, kbd_isr);
    atexit(dos_shutdown);
}
