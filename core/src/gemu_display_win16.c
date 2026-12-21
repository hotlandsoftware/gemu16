/*
 * gemu_display_win16.c - GEMU's window on Windows 3.1, with a native menu
 * bar: GEMU's gemu_display_win32.c.  The window is video_win16.c, the menu
 * bar gemu_menubar_win16.c; keys are bound by SDL key names (keys.c)
 * from the machine's action table and GEMU.INI.
 *
 * Alt or F10 puts focus on the menu bar, as in any Windows program, and so
 * does Ctrl+Shift+Tab, the SDL window's menu key.  Keys a machine binds,
 * Alt included, go to the machine.  Ctrl+Alt+2 opens the monitor window; on
 * a machine with several pictures Ctrl+Alt+1..N picks one, as in GEMU, and
 * the monitor is the console after them, as in QEMU (Ctrl+Alt+3 after two).
 */
#include "gemu_display_priv.h"
#include "gemu/video_win16.h"
#include "gemu_menubar_win16.h"
#include "input_dialog_win16.h"
#include "list_dialog_win16.h"
#include <commdlg.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W16_MAX_BINDINGS GEMU_DISPLAY_MAX_ACTIONS
#define W16_MAX_HELD     32
#define W16_MIN_WIDTH    320     /* without -scale: smallest picture width */
#define W16_TIMER_MS     5       /* frames are 16 ms: near enough, and easy on a 386 */

typedef struct W16Backend {
    GemuVideoWin16   *video;
    GemuDisplay      *parent;
    GemuMenubarWin16 *menubar;
    GemuInputSet      inputs;

    /* key → action bit mapping, built from action table + INI overrides */
    struct { GemuKey key; uint32_t bit; } bindings[W16_MAX_BINDINGS];
    int n_bindings;
    /* keys held down, for the action bits */
    GemuKey held[W16_MAX_HELD];
    int n_held;
    /* Keys that went down since the last poll, and those of them already up
     * again: those stay held until the next poll, so that the machine sees
     * a press shorter than the time between its polls */
    GemuKey fresh[W16_MAX_HELD], late_up[W16_MAX_HELD];
    int n_fresh, n_late_up;
    uint32_t held_bits;
    int      fb_w, fb_h;       /* the picture's pixels, for the pointer's */
    int      mouse_x, mouse_y; /* the last client position (-1: none yet) */
} W16Backend;

/* ── Binding table ───────────────────────────────────────────────────────── */

static void build_bindings(W16Backend *b) {
    const GemuInputSet *s = &b->inputs;
    b->n_bindings = 0;
    for (int i = 0; i < s->n_actions && b->n_bindings < W16_MAX_BINDINGS; i++) {
        char name[64];
        gemu_input_key(s, i, name, sizeof(name));
        GemuKey kc = gemu_key_from_name(name);
        if (!kc) continue;
        b->bindings[b->n_bindings].key = kc;
        b->bindings[b->n_bindings].bit = s->actions[i].bit;
        b->n_bindings++;
    }
}

static uint32_t key_bits(const W16Backend *b, GemuKey key) {
    uint32_t bits = 0;
    for (int i = 0; i < b->n_bindings; i++)
        if (b->bindings[i].key == key) bits |= b->bindings[i].bit;
    return bits;
}

static bool in_list(const GemuKey *l, int n, GemuKey key) {
    for (int i = 0; i < n; i++)
        if (l[i] == key) return true;
    return false;
}
static void drop_from(GemuKey *l, int *n, GemuKey key) {
    for (int i = 0; i < *n; i++)
        if (l[i] == key) { l[i] = l[--*n]; return; }
}

static void set_held(W16Backend *b, GemuKey key, bool down) {
    if (down) {
        if (in_list(b->held, b->n_held, key) && !in_list(b->late_up, b->n_late_up, key))
            return;                  /* auto-repeat */
        drop_from(b->late_up, &b->n_late_up, key);
        if (!in_list(b->fresh, b->n_fresh, key) && b->n_fresh < W16_MAX_HELD) b->fresh[b->n_fresh++] = key;
    } else if (in_list(b->fresh, b->n_fresh, key)) {   /* down and up since the last poll */
        if (!in_list(b->late_up, b->n_late_up, key) && b->n_late_up < W16_MAX_HELD)
            b->late_up[b->n_late_up++] = key;
        return;
    }
    for (int i = 0; i < b->n_held; i++)
        if (b->held[i] == key) {
            if (!down) b->held[i] = b->held[--b->n_held];
            return;
        }
    if (down && b->n_held < W16_MAX_HELD) b->held[b->n_held++] = key;
}

/* The held actions, from the keys down (a key bound to two actions, or two
 * keys to one, both work). */
static void update_actions(W16Backend *b) {
    uint32_t bits = 0;
    for (int i = 0; i < b->n_held; i++) bits |= key_bits(b, b->held[i]);
    b->held_bits = bits;
}

static void release_all_keys(W16Backend *b) {
    b->n_held = b->n_fresh = b->n_late_up = 0;
    b->held_bits = 0;
}

/* ── Pointer ─────────────────────────────────────────────────────────────── */

static void pointer_update(W16Backend *b, int x, int y, bool button, bool pressed,
                           bool right_button, bool right_pressed) {
    GemuDisplay *d = b->parent;
    if (b->mouse_x >= 0) {
        d->pointer.rel_x += x - b->mouse_x;
        d->pointer.rel_y += y - b->mouse_y;
    }
    b->mouse_x = x;
    b->mouse_y = y;
    d->pointer.button = button;
    d->pointer.pressed = d->pointer.pressed || pressed;
    d->pointer.right_button = right_button;
    d->pointer.right_pressed = d->pointer.right_pressed || right_pressed;
    int px, py, aw, ah;
    gemu_video_win16_picture_rect(b->video, &px, &py, &aw, &ah);
    x -= px;
    y -= py;
    if (aw <= 0 || ah <= 0 || x < 0 || y < 0 || x >= aw || y >= ah) {
        d->pointer.x = d->pointer.y = -1;
        return;
    }
    d->pointer.x = (int)((long)x * b->fb_w / aw);
    d->pointer.y = (int)((long)y * b->fb_h / ah);
}

/* ── Window messages ─────────────────────────────────────────────────────── */

static bool ctrl_down(void)  { return GetKeyState(VK_CONTROL) < 0; }
static bool shift_down(void) { return GetKeyState(VK_SHIFT) < 0; }

static bool on_message(void *ud, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT *result) {
    W16Backend  *b = ud;
    GemuDisplay *d = b->parent;
    *result = 0;

    switch (msg) {
    case WM_CLOSE:
        d->quit = true;              /* the machine's loop ends; destroy follows */
        return true;

    case WM_KEYDOWN: case WM_SYSKEYDOWN:
    case WM_KEYUP:   case WM_SYSKEYUP: {
        bool down = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN);
        if (down && d->n_heads > 1 && wp >= '1' && wp < '1' + d->n_heads && ctrl_down() &&
            GetKeyState(VK_MENU) < 0) {
            /* Ctrl+Alt+1..9 switches monitors, as in QEMU (and GEMU) */
            release_all_keys(b);
            gemu_display_select_head(d, (int)(wp - '1'));
            return true;
        }
        if (down && wp == '1' + (d->n_heads > 1 ? d->n_heads : 1) && ctrl_down() &&
            GetKeyState(VK_MENU) < 0) {
            /* the monitor, as QEMU's: the console after the pictures'
             * (Ctrl+Alt+2, or 3 after two) */
            release_all_keys(b);
            gemu_monitor_window_show(d->monitor);
            return true;
        }
        if (down && wp == VK_TAB && ctrl_down() && shift_down()) {
            /* the menu key, as in the SDL window */
            release_all_keys(b);
            SendMessage(hwnd, WM_SYSCOMMAND, SC_KEYMENU, 0L);
            return true;
        }
        GemuKey kc = gemu_key_from_vk(wp, lp);
        if (!kc) return false;
        /* with Alt held it's Windows': Alt+F, Alt+F4, Alt+Tab... */
        if (down && msg == WM_SYSKEYDOWN && !key_bits(b, gemu_key_from_vk(VK_MENU, 0)))
            return false;
        if (down && wp == VK_DELETE) gemu_display_push_raw(d, 0x7F);   /* (no WM_CHAR) */
        set_held(b, kc, down);
        if (key_bits(b, kc)) {
            update_actions(b);
            return msg == WM_KEYDOWN || msg == WM_KEYUP || down;
        }
        return false;                /* Alt, F10, Alt+F4... do what they do in Windows */
    }

    case WM_CHAR:
        if (wp > 0 && wp < 0x80) gemu_display_push_raw(d, (uint8_t)wp);
        return true;

    case WM_KILLFOCUS:
    case WM_INITMENU:
        release_all_keys(b);         /* no key stuck down while we can't see it go up */
        return false;

    case WM_MOUSEMOVE:
        pointer_update(b, (short)LOWORD(lp), (short)HIWORD(lp),
                       (wp & MK_LBUTTON) != 0, false, (wp & MK_RBUTTON) != 0, false);
        return true;

    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
    case WM_LBUTTONUP:   case WM_RBUTTONUP:
        /* held, the mouse is ours outside the window too: its release comes */
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) SetCapture(hwnd);
        else if (!(wp & (MK_LBUTTON | MK_RBUTTON))) ReleaseCapture();
        pointer_update(b, (short)LOWORD(lp), (short)HIWORD(lp),
                       (wp & MK_LBUTTON) != 0, msg == WM_LBUTTONDOWN,
                       (wp & MK_RBUTTON) != 0, msg == WM_RBUTTONDOWN);
        return true;

    case WM_INITMENUPOPUP:
        return HIWORD(lp) == 0 && gemu_menubar_win16_init_popup(b->menubar, (HMENU)wp);

    case WM_COMMAND:
        return LOWORD(lp) == 0 && gemu_menubar_win16_command(b->menubar, wp);
    }
    return false;
}

/* ── Backend callbacks ───────────────────────────────────────────────────── */

static void w16_do_take_indexed(GemuDisplay *d, const uint8_t *px, const uint8_t *const *rows,
                                const uint32_t *pal, unsigned mask, int w, int h) {
    W16Backend *b = d->backend;
    gemu_video_win16_take_indexed(b->video, px, rows, pal, mask, w, h);
}

#ifdef GEMU_REALMODE
static void w16_do_take_band(GemuDisplay *d, const uint8_t *const *rows, const uint32_t *pal,
                             unsigned mask, int w, int h, int y0, int n) {
    W16Backend *b = d->backend;
    gemu_video_win16_take_band(b->video, rows, pal, mask, w, h, y0, n);
}
#endif

static void w16_do_draw(GemuDisplay *d) {
    W16Backend *b = d->backend;
    gemu_video_win16_draw(b->video);
}

static uint32_t w16_do_poll(GemuDisplay *d) {
    W16Backend *b = d->backend;
    /* Keys come in between polls too, while gemu_sleep_ms() waits: what has
     * come since the last poll is this frame's, and a key that's been up
     * again since is let go at the next one. */
    gemu_video_win16_poll();
    uint32_t bits = b->held_bits;
    int n_late = b->n_late_up;
    b->n_fresh = b->n_late_up = 0;
    if (n_late) {
        GemuKey late[W16_MAX_HELD];
        memcpy(late, b->late_up, (size_t)n_late * sizeof *late);
        for (int i = 0; i < n_late; i++) set_held(b, late[i], false);
        update_actions(b);
    }
    return bits;
}

static bool w16_do_is_key_held(GemuDisplay *d, const char *name) {
    W16Backend *b = d->backend;
    GemuKey kc = gemu_key_from_name(name);
    return kc && in_list(b->held, b->n_held, kc);
}

static void w16_do_set_title(GemuDisplay *d, const char *title) {
    W16Backend *b = d->backend;
    gemu_video_win16_set_title(b->video, title);
}

/* Another monitor: its picture, at the scale the window has now */
static void w16_do_set_geometry(GemuDisplay *d, int w, int h, int aspect_w, int aspect_h) {
    W16Backend *b = d->backend;
    b->fb_w = w > 0 ? w : 1;
    b->fb_h = h > 0 ? h : 1;
    gemu_video_win16_set_geometry(b->video, w, h, aspect_w, aspect_h);
}

/* (GEMU16 real mode: the menus, dialogs and setting up - a code segment of its own, so
 * that Windows needn't keep it in memory with the rest while a machine runs) */
#ifdef GEMU_CODESEG
#pragma code_seg("gemu_display_win16_COLD", "CODE")
#endif

static void w16_do_destroy(GemuDisplay *d) {
    W16Backend *b = d->backend;
    if (!b) return;
    gemu_menubar_win16_free(b->menubar);
    gemu_video_win16_destroy(b->video);
    free(b);
    d->backend = NULL;
    timeEndPeriod(W16_TIMER_MS);
}

/* ── Window menu hooks ───────────────────────────────────────────────────── */

static GemuMenu *build_menubar(void *ud) {
    return gemu_display_build_menubar(ud);
}

static void w16_ui_menus_changed(GemuDisplay *d) {
    W16Backend *b = d->backend;
    if (!gemu_display_show_menubar()) return;       /* -display win16,show-menubar=off */
    gemu_menubar_win16_free(b->menubar);
    b->menubar = gemu_menubar_win16_new(gemu_video_win16_window(b->video), build_menubar, d);
    gemu_video_win16_menu_changed(b->video);
}

static void w16_ui_about(GemuDisplay *d) {
    W16Backend *b = d->backend;
    gemu_win16_message_box(gemu_video_win16_window(b->video), gemu_display_about_text(), "About GEMU",
               MB_OK | MB_ICONINFORMATION);
}

static void w16_ui_message(GemuDisplay *d, const char *text) {
    W16Backend *b = d->backend;
    release_all_keys(b);
    gemu_win16_message_box(gemu_video_win16_window(b->video), text, "GEMU", MB_OK | MB_ICONEXCLAMATION);
}

static bool w16_ui_choose_file(GemuDisplay *d, const char *title, char *path, size_t len) {
    W16Backend *b = d->backend;
    OPENFILENAME ofn;
    memset(&ofn, 0, sizeof(ofn));
    path[0] = 0;
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = gemu_video_win16_window(b->video);
    ofn.lpstrFilter = "All files (*.*)\0*.*\0";
    ofn.lpstrFile   = path;
    ofn.nMaxFile    = len;
    ofn.lpstrTitle  = title;
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    release_all_keys(b);
    return GetOpenFileName(&ofn) != 0;
}

static int w16_ui_choose_item(GemuDisplay *d, const char *title, const char *prompt,
                              const char *accept, const char *const *items, int n, int sel) {
    W16Backend *b = d->backend;
    release_all_keys(b);
    int picked = gemu_list_dialog_win16(gemu_video_win16_window(b->video), title, prompt,
                                        accept, items, n, sel);
    release_all_keys(b);
    return picked;
}

/* Input > (device): its keys, in a dialog; the machine waits meanwhile */
static void w16_do_set_input(GemuDisplay *d, const GemuDisplayConfig *cfg) {
    W16Backend *b = d->backend;
    gemu_input_set_init(&b->inputs, cfg);
    build_bindings(b);
    release_all_keys(b);
}

static int w16_ui_input_pages(GemuDisplay *d) {
    W16Backend *b = d->backend;
    return gemu_input_page_count(&b->inputs);
}

static void w16_ui_input_page_label(GemuDisplay *d, int page, char *buf, size_t len) {
    W16Backend *b = d->backend;
    gemu_input_page_label(&b->inputs, page, buf, len);
}

static void w16_ui_input_config(GemuDisplay *d, int page) {
    W16Backend *b = d->backend;
    release_all_keys(b);
    gemu_input_dialog_win16(gemu_video_win16_window(b->video), &b->inputs, page);
    build_bindings(b);
    release_all_keys(b);
}

static void w16_do_reset_input_bindings(GemuDisplay *d) {
    W16Backend *b = d->backend;
    if (!gemu_input_reset(&b->inputs))
        gemu_win16_message_box(gemu_video_win16_window(b->video), "GEMU.INI could not be written.", "GEMU",
                   MB_OK | MB_ICONEXCLAMATION);
    build_bindings(b);
    release_all_keys(b);
}

/* ── Create ──────────────────────────────────────────────────────────────── */

GemuDisplay *gemu_display_win16_create(const GemuDisplayConfig *cfg) {
    char title[128];
    gemu_window_title(title, sizeof(title), NULL, false);
    W16Backend *b = calloc(1, sizeof(*b));
    GemuDisplay *d = calloc(1, sizeof(*d));
    if (!b || !d) { free(b); free(d); return NULL; }
    b->parent = d;
    b->fb_w = cfg->fb_width > 0 ? cfg->fb_width : 1;
    b->fb_h = cfg->fb_height > 0 ? cfg->fb_height : 1;
    b->mouse_x = b->mouse_y = -1;
    d->pointer.x = d->pointer.y = -1;

    /* Window size as GEMU's: 1x unless -scale asks for more - but at least
     * W16_MIN_WIDTH wide, room for the menu bar (CHIP-8's 64x32 at 1x
     * wouldn't have it). */
    int w = cfg->fb_width, h = cfg->fb_height;
    int scale = cfg->scale;
    if (!scale) {
        scale = 1;
        while (w * scale < W16_MIN_WIDTH) scale++;
        /* (the VIP's 64x128 is tall: leave room for the title and the menu) */
        while (scale > 1 && (long)h * scale > GetSystemMetrics(SM_CYSCREEN) - 80) scale--;
    }
    /* Windows 3.1 has no windows past 32767 pixels */
    while (scale > 1 && ((long)w * scale > 4000 || (long)h * scale > 4000)) scale--;

    GemuVideoWin16Spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.title         = title;
    spec.width         = w;
    spec.height        = h;
    spec.window_width  = w * scale;
    spec.window_height = h * scale;
    if (cfg->aspect_w > 0 && cfg->aspect_h > 0)
        spec.window_height = (int)((long)spec.window_width * cfg->aspect_h / cfg->aspect_w);
    if (cfg->window_width > 0)  spec.window_width  = cfg->window_width;
    if (cfg->window_height > 0) spec.window_height = cfg->window_height;
    spec.aspect_w      = cfg->aspect_w;
    spec.aspect_h      = cfg->aspect_h;
    spec.on_message    = on_message;
    spec.ud            = b;
    gemu_input_set_init(&b->inputs, cfg);
    build_bindings(b);
    d->backend         = b;
    b->video = gemu_video_win16_create(&spec);
    if (!b->video) { free(b); free(d); return NULL; }

    d->do_take_indexed = w16_do_take_indexed;
    d->do_draw         = w16_do_draw;
#ifdef GEMU_REALMODE
    d->do_take_band    = w16_do_take_band;
#endif
    d->do_poll         = w16_do_poll;
    d->do_set_title    = w16_do_set_title;
    d->do_set_geometry = w16_do_set_geometry;
    d->do_is_key_held  = w16_do_is_key_held;
    d->do_destroy      = w16_do_destroy;
    d->ui_about        = w16_ui_about;
    d->ui_menus_changed = w16_ui_menus_changed;
    d->ui_choose_file  = w16_ui_choose_file;
    d->ui_message      = w16_ui_message;
    d->ui_choose_item  = w16_ui_choose_item;
    d->ui_input_pages          = w16_ui_input_pages;
    d->ui_input_page_label     = w16_ui_input_page_label;
    d->ui_input_config         = w16_ui_input_config;
    d->do_reset_input_bindings = w16_do_reset_input_bindings;
    d->do_set_input            = w16_do_set_input;

    w16_ui_menus_changed(d);

    timeBeginPeriod(W16_TIMER_MS);
    return d;
}
