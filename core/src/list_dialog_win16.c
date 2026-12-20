/*
 * A list to pick one item from, for the Windows 3.1 window: which device to
 * plug in, and where.  GEMU's list_dialog_win32.c: a list box, the accept
 * button and Cancel.  Modal, with its own message loop, as
 * input_dialog_win16.c: the machine waits while it's open.
 */
#include "list_dialog_win16.h"
#include "win16_dll.h"
#include "gemu/gemu_display.h"
#include <stdio.h>
#include <string.h>

enum { ID_LIST = 100 };          /* the accept button is IDOK, Cancel IDCANCEL */
/* (the line dialog's edit control has ID_LIST too) */

#define CLASS_NAME "GemuListWindow"
#define COLUMNS 46               /* the list's, in characters */
#define ROWS    6

typedef struct {
    HWND   hwnd, list;               /* the list, or the line's edit control */
    int    picked;
    bool   done;
    char  *line;                     /* the line dialog: its text, and room */
    size_t line_len;
} ListDialog;

static void finish(ListDialog *d, bool take) {
    if (d->line) {
        if (take) GetWindowText(d->list, d->line, (int)d->line_len);
        d->picked = take ? 0 : -1;
    } else {
        d->picked = take ? (int)SendMessage(d->list, LB_GETCURSEL, 0, 0L) : -1;
        if (d->picked < 0) d->picked = -1;      /* LB_ERR: none */
    }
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

/* The list (items), or a line to type (line) */
static int run(HWND owner, const char *title, const char *prompt, const char *accept,
               const char *const *items, int n, int sel, char *line, size_t line_len) {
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
    /* A title that is already a whole window title (the Open dialog's,
       standing in for COMMDLG) is used as it is. */
    if (strncmp(title, "GEMU", 4) == 0) snprintf(full, sizeof(full), "%s", title);
    else gemu_window_title(full, sizeof(full), title, false);
    snprintf(button, sizeof(button), "&%s", accept);

    int cw, ch;
    gemu_win16_dialog_units(&cw, &ch);
    int m = cw, bw = 11 * cw, bh = ch * 7 / 4, w = COLUMNS * cw + 2 * m;
    int list_y = m + ch + 4, list_h = line ? ch * 3 / 2 : ROWS * ch + 2;
    int buttons_y = list_y + list_h + m;
    int h = buttons_y + bh + m;

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r, o;
    SetRect(&r, 0, 0, w, h);
#ifdef GEMU_WIN2
    AdjustWindowRect(&r, style, FALSE);         /* (no extended styles) */
#else
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
#endif
    int ww = r.right - r.left, wh = r.bottom - r.top;
    if (owner) GetWindowRect(owner, &o);        /* over the middle of the main window */
    else SetRect(&o, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    int x = o.left + (o.right - o.left - ww) / 2, y = o.top + (o.bottom - o.top - wh) / 2;
    if (x + ww > GetSystemMetrics(SM_CXSCREEN)) x = GetSystemMetrics(SM_CXSCREEN) - ww;
    if (y + wh > GetSystemMetrics(SM_CYSCREEN)) y = GetSystemMetrics(SM_CYSCREEN) - wh;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    ListDialog d;
    memset(&d, 0, sizeof(d));
    d.picked = -1;
#ifdef GEMU_WIN2
    d.hwnd = CreateWindow(CLASS_NAME, full, style,
                          x, y, ww, wh, owner, 0, gemu_win16_instance, NULL);
#else
    d.hwnd = CreateWindowEx(WS_EX_DLGMODALFRAME, CLASS_NAME, full, style,
                            x, y, ww, wh, owner, 0, gemu_win16_instance, NULL);
#endif
    if (!d.hwnd) return -1;
    control(d.hwnd, "STATIC", prompt, SS_LEFT | SS_NOPREFIX, m, m, w - 2 * m, ch, -1);
    d.line = line;
    d.line_len = line_len;
    d.list = line ? control(d.hwnd, "EDIT", line, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                            m, list_y, w - 2 * m, list_h, ID_LIST)
                  : control(d.hwnd, "LISTBOX", "", WS_TABSTOP | WS_BORDER | WS_VSCROLL | LBS_NOTIFY,
                            m, list_y, w - 2 * m, list_h, ID_LIST);
    control(d.hwnd, "BUTTON", button, WS_TABSTOP | BS_DEFPUSHBUTTON,
            w - 2 * (m + bw), buttons_y, bw, bh, IDOK);
    control(d.hwnd, "BUTTON", "Cancel", WS_TABSTOP | BS_PUSHBUTTON,
            w - m - bw, buttons_y, bw, bh, IDCANCEL);
    if (!d.list) { DestroyWindow(d.hwnd); return -1; }
    if (line) {
        SendMessage(d.list, EM_LIMITTEXT, (WPARAM)(line_len - 1), 0L);
        SendMessage(d.list, EM_SETSEL, 0, MAKELPARAM(0, -1));
    } else {
        for (int i = 0; i < n; i++) SendMessage(d.list, LB_ADDSTRING, 0, (LPARAM)(LPSTR)items[i]);
        SendMessage(d.list, LB_SETCURSEL, sel, 0L);
    }
    SetWindowLong(d.hwnd, 0, (LONG)&d);

    if (owner) EnableWindow(owner, FALSE);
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

    if (owner) EnableWindow(owner, TRUE);       /* before it goes, or another program comes up */
    SetWindowLong(d.hwnd, 0, 0L);
    DestroyWindow(d.hwnd);
    if (owner) SetFocus(owner);
    if (quit) PostQuitMessage((int)msg.wParam);
    return quit ? -1 : d.picked;
}

int gemu_list_dialog_win16(HWND owner, const char *title, const char *prompt,
                           const char *accept, const char *const *items, int n, int sel) {
    return run(owner, title, prompt, accept, items, n, sel, NULL, 0);
}

bool gemu_line_dialog_win16(HWND owner, const char *title, const char *prompt,
                            char *buf, size_t len) {
    return len > 1 && run(owner, title, prompt, "OK", NULL, 0, 0, buf, len) == 0;
}
