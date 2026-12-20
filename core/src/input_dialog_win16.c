/*
 * Input > (device) in the Windows 3.1 window: the keys of the device's
 * buttons - a list of the buttons; Set (Enter, or a double-click) and then
 * the key to use, Clear, Default.  Every change goes to GEMU.INI at once
 * (gemu_input_set_key()).  GEMU's input_dialog_win32.c, with a list box for
 * the list view 3.1 doesn't have, and no controllers.
 *
 * Modal, with its own message loop: the machine waits while it's open, and
 * the key being set is taken before the dialog keys (Tab, Enter, Esc, Alt)
 * do anything - any key can be bound, so the Set key button turns into
 * Cancel meanwhile.
 */
#include "input_dialog_win16.h"
#include "win16_dll.h"
#include <stdio.h>
#include <string.h>

enum { ID_LIST = 100, ID_CLEAR, ID_DEFAULT, ID_CLOSE, ID_STATUS };   /* Set key is IDOK */

#define CLASS_NAME "GemuInputWindow"
#define HINT "Pick a button and press Enter (or double-click it), then the key to use."
#define ROWS       10      /* the list's, and where its Key column is, in characters */
#define KEY_COLUMN 16

typedef struct {
    const GemuInputSet *set;
    int   first, count;          /* its actions on this page: row i is first + i */
    HWND  hwnd, list, status, b_set;
    int   capturing;             /* the row whose key comes next, or -1 */
    bool  done;
} InputDialog;

#ifdef GEMU_WIN2
/* Windows 2's list boxes have no tab stops: the key column is reached with
 * spaces, as wide as the font (proportional) needs. */
static void key_column(InputDialog *d, char *text, size_t n) {
    int cw, ch;
    gemu_win16_dialog_units(&cw, &ch);
    HDC dc = GetDC(d->list);
    size_t len = strlen(text);
    while (len + 1 < n && LOWORD(GetTextExtent(dc, text, (int)len)) < KEY_COLUMN * cw) {
        text[len++] = ' ';
        text[len] = 0;
    }
    ReleaseDC(d->list, dc);
}
#endif

static void set_row(InputDialog *d, int row, bool replace) {
    char key[64], text[128];
    gemu_input_key(d->set, d->first + row, key, sizeof(key));
#ifdef GEMU_WIN2
    snprintf(text, sizeof(text), "%s", d->set->actions[d->first + row].name);
    key_column(d, text, sizeof(text) - 32);
    size_t used = strlen(text);
    snprintf(text + used, sizeof(text) - used, "%s", key[0] ? key : "(none)");
#else
    snprintf(text, sizeof(text), "%s\t%s", d->set->actions[d->first + row].name, key[0] ? key : "(none)");
#endif
    if (replace) SendMessage(d->list, LB_DELETESTRING, row, 0L);
    SendMessage(d->list, LB_INSERTSTRING, row, (LPARAM)(LPSTR)text);
}

static void end_capture(InputDialog *d, const char *msg) {
    d->capturing = -1;
    SetWindowText(d->b_set, "&Set key...");
    SetWindowText(d->status, msg);
}

static int selected(InputDialog *d) { return (int)SendMessage(d->list, LB_GETCURSEL, 0, 0L); }

static void start_capture(InputDialog *d) {
    int row = selected(d);
    if (row < 0) { SetWindowText(d->status, "Pick a button first."); return; }
    d->capturing = row;
    SetWindowText(d->b_set, "Cancel");
    char msg[160];
    snprintf(msg, sizeof(msg), "Press the key for %s...", d->set->actions[d->first + row].name);
    SetWindowText(d->status, msg);
    SetFocus(d->list);
}

static void bind(InputDialog *d, int row, const char *key) {
    char msg[160];
    if (gemu_input_set_key(d->set, d->first + row, key))
        snprintf(msg, sizeof(msg), "%s: %s", d->set->actions[d->first + row].name, key[0] ? key : "(none)");
    else
        snprintf(msg, sizeof(msg), "GEMU.INI could not be written.");
    int top = (int)SendMessage(d->list, LB_GETTOPINDEX, 0, 0L);
    SendMessage(d->list, WM_SETREDRAW, FALSE, 0L);
    set_row(d, row, true);
    SendMessage(d->list, LB_SETCURSEL, row, 0L);
    SendMessage(d->list, LB_SETTOPINDEX, top, 0L);
    SendMessage(d->list, WM_SETREDRAW, TRUE, 0L);
    InvalidateRect(d->list, NULL, TRUE);
    end_capture(d, msg);
}

LRESULT CALLBACK __export gemu_input_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    InputDialog *d = (InputDialog *)GetWindowLong(hwnd, 0);
    if (!d) return DefWindowProc(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_SETFOCUS:                         /* back from another program */
        SetFocus(d->list);
        return 0;
    case WM_CLOSE:
        d->done = true;
        return 0;
    case WM_COMMAND: {
        int row = selected(d);
        switch (wp) {
        case IDOK:                            /* Set key, or Enter */
            if (d->capturing >= 0) end_capture(d, HINT);
            else start_capture(d);
            return 0;
        case ID_CLEAR:
            if (row >= 0) bind(d, row, "");
            return 0;
        case ID_DEFAULT:
            if (row >= 0) {
                const char *key = d->set->actions[d->first + row].default_key;
                bind(d, row, key ? key : "");
            }
            return 0;
        case ID_CLOSE: case IDCANCEL:         /* Esc */
            d->done = true;
            return 0;
        case ID_LIST:
            if (HIWORD(lp) == LBN_DBLCLK)
                start_capture(d);
            else if (HIWORD(lp) == LBN_SELCHANGE && d->capturing >= 0 && row != d->capturing)
                end_capture(d, HINT);         /* another button picked */
            return 0;
        }
        break;
    }
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

static HWND control(HWND parent, const char *cls, const char *text, DWORD style,
                    int x, int y, int w, int h, int id) {
    return CreateWindow(cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                        parent, (HMENU)id, gemu_win16_instance, NULL);
}

bool gemu_input_dialog_win16(HWND owner, const GemuInputSet *set, int page) {
    static bool registered;
    if (!registered) {
        WNDCLASS wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc   = gemu_input_wndproc;
        wc.cbWndExtra    = sizeof(InputDialog *);
        wc.hInstance     = gemu_win16_instance;
        wc.hCursor       = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = CLASS_NAME;
        /* (fails if another copy of GEMU has: see video_win16.c) */
        registered = RegisterClass(&wc) != 0 || gemu_win16_previous;
        if (!registered) return false;
    }

    InputDialog d;
    memset(&d, 0, sizeof(d));
    d.set = set;
    d.capturing = -1;
    gemu_input_page_range(set, page, &d.first, &d.count);

    char label[64], what[80], title[160];
    gemu_input_page_label(set, page, label, sizeof(label));
    snprintf(what, sizeof(what), "Input: %s", label);
    gemu_window_title(title, sizeof(title), what, false);

    /* Laid out in characters of the system font, which the controls use */
    int cw, ch;
    gemu_win16_dialog_units(&cw, &ch);
    int m = cw, bw = 11 * cw, bh = ch * 7 / 4, w = 4 * bw + 6 * m;
    int list_y = m + ch + 2, list_h = ROWS * ch + 2;
    int buttons_y = list_y + list_h + m, status_y = buttons_y + bh + m;
    int h = status_y + 2 * ch + m;

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r, o;
    SetRect(&r, 0, 0, w, h);
#ifdef GEMU_WIN2
    AdjustWindowRect(&r, style, FALSE);         /* (no extended styles) */
#else
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
#endif
    int ww = r.right - r.left, wh = r.bottom - r.top;
    GetWindowRect(owner, &o);                 /* over the middle of the main window */
    int x = o.left + (o.right - o.left - ww) / 2, y = o.top + (o.bottom - o.top - wh) / 2;
    if (x + ww > GetSystemMetrics(SM_CXSCREEN)) x = GetSystemMetrics(SM_CXSCREEN) - ww;
    if (y + wh > GetSystemMetrics(SM_CYSCREEN)) y = GetSystemMetrics(SM_CYSCREEN) - wh;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
#ifdef GEMU_WIN2
    d.hwnd = CreateWindow(CLASS_NAME, title, style,
                          x, y, ww, wh, owner, 0, gemu_win16_instance, NULL);
#else
    d.hwnd = CreateWindowEx(WS_EX_DLGMODALFRAME, CLASS_NAME, title, style,
                            x, y, ww, wh, owner, 0, gemu_win16_instance, NULL);
#endif
    if (!d.hwnd) return false;

    control(d.hwnd, "STATIC", "Button", SS_LEFT, m + 3, m, KEY_COLUMN * cw, ch, -1);
    control(d.hwnd, "STATIC", "Key", SS_LEFT, m + 3 + KEY_COLUMN * cw, m, 8 * cw, ch, -1);
    d.list = control(d.hwnd, "LISTBOX", "", WS_TABSTOP | WS_BORDER | WS_VSCROLL |
                     LBS_NOTIFY | LBS_USETABSTOPS, m, list_y, w - 2 * m, list_h, ID_LIST);
    d.b_set = control(d.hwnd, "BUTTON", "&Set key...", WS_TABSTOP | BS_DEFPUSHBUTTON,
                      m, buttons_y, bw, bh, IDOK);
    control(d.hwnd, "BUTTON", "C&lear", WS_TABSTOP | BS_PUSHBUTTON,
            2 * m + bw, buttons_y, bw, bh, ID_CLEAR);
    control(d.hwnd, "BUTTON", "&Default", WS_TABSTOP | BS_PUSHBUTTON,
            3 * m + 2 * bw, buttons_y, bw, bh, ID_DEFAULT);
    control(d.hwnd, "BUTTON", "&Close", WS_TABSTOP | BS_PUSHBUTTON,
            w - m - bw, buttons_y, bw, bh, ID_CLOSE);
    d.status = control(d.hwnd, "STATIC", HINT, SS_LEFT | SS_NOPREFIX,
                       m, status_y, w - 2 * m, 2 * ch, ID_STATUS);
    if (!d.list || !d.b_set || !d.status) { DestroyWindow(d.hwnd); return false; }

    int tab = KEY_COLUMN * 4;                 /* in quarters of a character */
    SendMessage(d.list, LB_SETTABSTOPS, 1, (LPARAM)(int FAR *)&tab);
    for (int i = 0; i < d.count; i++) set_row(&d, i, false);
    SendMessage(d.list, LB_SETCURSEL, 0, 0L);
    SetWindowLong(d.hwnd, 0, (LONG)&d);

    EnableWindow(owner, FALSE);
    ShowWindow(d.hwnd, SW_SHOW);
    SetFocus(d.list);

    MSG msg;
    bool quit = false;
    while (!d.done) {
        if (!GetMessage(&msg, 0, 0, 0)) { quit = true; break; }
        bool ours = msg.hwnd == d.hwnd || IsChild(d.hwnd, msg.hwnd);
        if (ours && d.capturing >= 0) {
            if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
                /* (not the Enter that picked the button, still held: it
                 * repeats) */
                const char *name = gemu_key_name(gemu_key_from_vk(msg.wParam, msg.lParam));
                if (!(HIWORD(msg.lParam) & KF_REPEAT) && *name) bind(&d, d.capturing, name);
                continue;                     /* nothing else sees it */
            }
            if (msg.message == WM_CHAR || msg.message == WM_SYSCHAR) continue;
        }
        if (ours && IsDialogMessage(d.hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    EnableWindow(owner, TRUE);                /* before it goes, or another program comes up */
    SetWindowLong(d.hwnd, 0, 0L);
    DestroyWindow(d.hwnd);
    SetFocus(owner);
    if (quit) PostQuitMessage((int)msg.wParam);
    return true;
}
