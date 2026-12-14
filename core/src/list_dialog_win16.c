/*
 * A list to pick one item from, for the Windows 3.1 window: which device to
 * plug in, and where.  GEMU's list_dialog_win32.c: a list box, the accept
 * button and Cancel.  Modal, with its own message loop, as
 * input_dialog_win16.c: the machine waits while it's open.
 */
#include "list_dialog_win16.h"
#include "gemu/gemu_display.h"
#include <stdio.h>
#include <string.h>

enum { ID_LIST = 100 };          /* the accept button is IDOK, Cancel IDCANCEL */

#define CLASS_NAME "GemuListWindow"
#define COLUMNS 46               /* the list's, in characters */
#define ROWS    6

typedef struct {
    HWND hwnd, list;
    int  picked;
    bool done;
} ListDialog;

static void finish(ListDialog *d, bool take) {
    d->picked = take ? (int)SendMessage(d->list, LB_GETCURSEL, 0, 0L) : -1;
    if (d->picked < 0) d->picked = -1;          /* LB_ERR: none */
    d->done = true;
}

LRESULT CALLBACK __export gemu_list_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ListDialog *d = (ListDialog *)GetWindowLong(hwnd, 0);
    if (!d) return DefWindowProc(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_SETFOCUS:                           /* back from another program */
        SetFocus(d->list);
        return 0;
    case WM_CLOSE:
        finish(d, false);
        return 0;
    case WM_COMMAND:
        switch (wp) {
        case IDOK:     finish(d, true);  return 0;
        case IDCANCEL: finish(d, false); return 0;
        case ID_LIST:
            if (HIWORD(lp) == LBN_DBLCLK) finish(d, true);
            return 0;
        }
        break;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

static HWND control(HWND parent, const char *cls, const char *text, DWORD style,
                    int x, int y, int w, int h, int id) {
    return CreateWindow(cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                        parent, (HMENU)id, gemu_win16_instance, NULL);
}

int gemu_list_dialog_win16(HWND owner, const char *title, const char *prompt,
                           const char *accept, const char *const *items, int n, int sel) {
    static bool registered;
    if (!registered) {
        WNDCLASS wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc   = gemu_list_wndproc;
        wc.cbWndExtra    = sizeof(ListDialog *);
        wc.hInstance     = gemu_win16_instance;
        wc.hCursor       = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = CLASS_NAME;
        /* (fails if another copy of GEMU has: see video_win16.c) */
        registered = RegisterClass(&wc) != 0 || gemu_win16_previous;
        if (!registered) return -1;
    }

    char full[160], button[48];
    gemu_window_title(full, sizeof(full), title, false);
    snprintf(button, sizeof(button), "&%s", accept);

    int cw = LOWORD(GetDialogBaseUnits()), ch = HIWORD(GetDialogBaseUnits());
    int m = cw, bw = 11 * cw, bh = ch * 7 / 4, w = COLUMNS * cw + 2 * m;
    int list_y = m + ch + 4, list_h = ROWS * ch + 2, buttons_y = list_y + list_h + m;
    int h = buttons_y + bh + m;

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r, o;
    SetRect(&r, 0, 0, w, h);
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    GetWindowRect(owner, &o);                   /* over the middle of the main window */
    int x = o.left + (o.right - o.left - ww) / 2, y = o.top + (o.bottom - o.top - wh) / 2;
    if (x + ww > GetSystemMetrics(SM_CXSCREEN)) x = GetSystemMetrics(SM_CXSCREEN) - ww;
    if (y + wh > GetSystemMetrics(SM_CYSCREEN)) y = GetSystemMetrics(SM_CYSCREEN) - wh;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    ListDialog d;
    memset(&d, 0, sizeof(d));
    d.picked = -1;
    d.hwnd = CreateWindowEx(WS_EX_DLGMODALFRAME, CLASS_NAME, full, style,
                            x, y, ww, wh, owner, 0, gemu_win16_instance, NULL);
    if (!d.hwnd) return -1;
    control(d.hwnd, "STATIC", prompt, SS_LEFT | SS_NOPREFIX, m, m, w - 2 * m, ch, -1);
    d.list = control(d.hwnd, "LISTBOX", "", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                     m, list_y, w - 2 * m, list_h, ID_LIST);
    control(d.hwnd, "BUTTON", button, WS_TABSTOP | BS_DEFPUSHBUTTON,
            w - 2 * (m + bw), buttons_y, bw, bh, IDOK);
    control(d.hwnd, "BUTTON", "Cancel", WS_TABSTOP | BS_PUSHBUTTON,
            w - m - bw, buttons_y, bw, bh, IDCANCEL);
    if (!d.list) { DestroyWindow(d.hwnd); return -1; }
    for (int i = 0; i < n; i++) SendMessage(d.list, LB_ADDSTRING, 0, (LPARAM)(LPSTR)items[i]);
    SendMessage(d.list, LB_SETCURSEL, sel, 0L);
    SetWindowLong(d.hwnd, 0, (LONG)&d);

    EnableWindow(owner, FALSE);
    ShowWindow(d.hwnd, SW_SHOW);
    SetFocus(d.list);

    MSG msg;
    bool quit = false;
    while (!d.done) {
        if (!GetMessage(&msg, 0, 0, 0)) { quit = true; break; }
        if ((msg.hwnd == d.hwnd || IsChild(d.hwnd, msg.hwnd)) && IsDialogMessage(d.hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    EnableWindow(owner, TRUE);                  /* before it goes, or another program comes up */
    SetWindowLong(d.hwnd, 0, 0L);
    DestroyWindow(d.hwnd);
    SetFocus(owner);
    if (quit) PostQuitMessage((int)msg.wParam);
    return quit ? -1 : d.picked;
}
