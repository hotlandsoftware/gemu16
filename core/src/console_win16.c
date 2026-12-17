/* Printed text for a Windows program: see gemu/console.h. */
#include "gemu/console.h"
#include "gemu/video_win16.h"
#include "gemu/monitor.h"
#include <i86.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONSOLE_CLASS "GemuConsole"
#define OUT_MAX 16000
#define ERR_BOX_MAX   1000        /* more, or more lines, goes in the output window */
#define ERR_BOX_LINES 20

static char *out_text;            /* with \r\n, as an edit control wants it */
static unsigned out_len;
static char *err_text;            /* the same */
static unsigned err_len, err_lines;
static FILE *log_file;
static void (*tap)(const char *s, bool err, void *ud);
static void *tap_ud;

void gemu_console_tap(void (*fn)(const char *s, bool err, void *ud), void *ud) {
    tap = fn;
    tap_ud = ud;
}

static void log_line(const char *s) {
    if (!log_file) return;
    fputs(s, log_file);
    fflush(log_file);             /* it's for finding out why GEMU crashed, too */
}

bool gemu_log_open(const char *path) {
    if (log_file) fclose(log_file);
    log_file = fopen(path, "w");
    return log_file != NULL;
}

static char line[1600];           /* gemu_out's and gemu_err's: the stack is small */

/* s onto *text, with \r\n; the number of lines it ended. */
static unsigned append(char **text, unsigned *len, const char *s) {
    unsigned n = 0;
    if (!*text && !(*text = malloc(OUT_MAX))) return 0;
    for (; *s && *len + 3 < OUT_MAX; s++) {
        if (*s == '\n') { (*text)[(*len)++] = '\r'; n++; }
        (*text)[(*len)++] = *s;
    }
    (*text)[*len] = 0;
    return n;
}

void gemu_out(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log_line(line);
    if (tap) { tap(line, false, tap_ud); return; }
    append(&out_text, &out_len, line);
}

void gemu_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log_line(line);
    if (tap) { tap(line, true, tap_ud); return; }
    err_lines += append(&err_text, &err_len, line);
}

void gemu_log(const char *fmt, ...) {
    static char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log_line(line);
    if (tap) tap(line, false, tap_ud);
}

/* ── The output window ───────────────────────────────────────────────────── */

static HWND edit;
static bool closed;

LRESULT CALLBACK __export gemu_console_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        if (edit) MoveWindow(edit, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        return 0;
    case WM_SETFOCUS:
        if (edit) SetFocus(edit);
        return 0;
    case WM_DESTROY:
        edit = NULL;
        closed = true;
        return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

static void show_output(void) {
    WNDCLASS wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc   = gemu_console_wndproc;
    wc.hInstance     = gemu_win16_instance;
    wc.hIcon         = LoadIcon(gemu_win16_instance, MAKEINTRESOURCE(1));
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = CONSOLE_CLASS;
    /* (fails if another copy of GEMU has: classes are the program's, not the copy's) */
    if (!RegisterClass(&wc) && !gemu_win16_previous) return;

    HWND hwnd = CreateWindow(CONSOLE_CLASS, "GEMU", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT,
                             GetSystemMetrics(SM_CXSCREEN) * 9 / 10,
                             GetSystemMetrics(SM_CYSCREEN) * 7 / 10,
                             NULL, NULL, gemu_win16_instance, NULL);
    if (!hwnd) return;
    RECT r;
    GetClientRect(hwnd, &r);
    edit = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
                        ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                        0, 0, r.right, r.bottom, hwnd, (HMENU)1, gemu_win16_instance, NULL);
    if (edit) {
        SendMessage(edit, WM_SETFONT, (WPARAM)GetStockObject(ANSI_FIXED_FONT), 0L);
        SetWindowText(edit, out_text ? out_text : "");
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    MSG msg;
    while (!closed && GetMessage(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

bool gemu_ask_yes_no(const char *title, const char *text) {
    return MessageBox(NULL, text, title, MB_YESNO | MB_ICONINFORMATION | MB_TASKMODAL) == IDYES;
}

void gemu_console_show(void) {
    if (err_len && err_len <= ERR_BOX_MAX && err_lines <= ERR_BOX_LINES) {
        MessageBox(NULL, err_text, "GEMU", MB_OK | MB_ICONEXCLAMATION | MB_TASKMODAL);
    } else if (err_len) {         /* (a terminal's worth: the errors, then what was printed) */
        char *both = err_text;
        unsigned len = err_len;
        err_text = NULL;
        for (unsigned i = 0; i < out_len && len + 1 < OUT_MAX; i++) both[len++] = out_text[i];
        both[len] = 0;
        free(out_text);
        out_text = both;
        out_len = len;
        show_output();
    } else if (out_len) {
        show_output();
    }
    free(err_text);
    err_text = NULL;
    err_len = err_lines = 0;
    free(out_text);
    out_text = NULL;
    out_len = 0;
}

void gemu_exit(int code) {
    gemu_console_show();
    exit(code);
}

/* ── The terminal (gemu_terminal_open) ───────────────────────────────────── */

#define TERM_CLASS   "GemuTerminal"
#define TERM_MAX     24000u       /* the text kept: more, and the oldest goes */
#define TERM_CUT     8000u
#define TERM_LINE    256
#define TERM_RXQ     512
#define TERM_COLS    80

static HWND term_win, term_edit;
static WNDPROC term_edit_proc;
static struct GemuMonitor *term_mon;
static char *term_text;           /* what the window shows, with \r\n */
static unsigned term_len, term_shown_from;   /* changed from term_shown_from on */
static bool term_reshow, term_open, term_interrupted;
static unsigned term_col;         /* where the next character goes: a terminal's 80 columns */
static char term_line[TERM_LINE]; /* being typed: echoed, not yet sent */
static unsigned term_line_len;
static unsigned char term_rxq[TERM_RXQ];
static unsigned term_rx_head, term_rx_tail;

static void term_mark(unsigned from) {
    if (from < term_shown_from) term_shown_from = from;
}

static void term_put(char c) {
    if (term_len + 3 >= TERM_MAX) {   /* drop the oldest lines */
        unsigned cut = TERM_CUT;
        while (cut < term_len && term_text[cut - 1] != '\n') cut++;
        memmove(term_text, term_text + cut, term_len - cut);
        term_len -= cut;
        term_reshow = true;
    }
    term_mark(term_len);
    if (c != '\n' && term_col >= TERM_COLS) {     /* the line's full: on the next */
        term_text[term_len++] = '\r';
        term_text[term_len++] = '\n';
        term_col = 0;
    }
    if (c == '\n') term_text[term_len++] = '\r';
    term_text[term_len++] = c;
    term_col = c == '\n' ? 0 : c == '\t' ? (term_col + 8) & ~7u : term_col + 1;
}

static void term_unput(void) {
    if (!term_len || term_text[term_len - 1] == '\n') return;
    term_len--;
    if (term_col) term_col--;
    term_mark(term_len);
}

static void term_rx(unsigned char c) {
    unsigned next = (term_rx_tail + 1) % TERM_RXQ;
    if (next == term_rx_head) return;
    term_rxq[term_rx_tail] = c;
    term_rx_tail = next;
}

/* A key typed: the line discipline (echo, Backspace, Enter, Ctrl+C). */
static void term_key(unsigned c) {
    if (c == 3) { term_interrupted = true; return; }
    if (c == '\r' || c == '\n') {
        for (unsigned i = 0; i < term_line_len; i++) term_rx((unsigned char)term_line[i]);
        term_rx('\n');
        term_line_len = 0;
        term_put('\n');
    } else if (c == 8) {
        if (term_line_len) { term_line_len--; term_unput(); }
    } else if (c >= 0x20 && c != 0x7F && term_line_len < TERM_LINE - 1) {
        term_line[term_line_len++] = (char)c;
        term_put((char)c);
    }
}

LRESULT CALLBACK __export gemu_terminal_edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CHAR:
        term_key((unsigned)wp);
        return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (wp == '2' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) < 0) {
            if (term_mon) gemu_monitor_window_show(term_mon);
            return 0;
        }
        break;
    }
    return CallWindowProc((FARPROC)term_edit_proc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK __export gemu_terminal_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        if (term_edit) MoveWindow(term_edit, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        return 0;
    case WM_SETFOCUS:
        if (term_edit) SetFocus(term_edit);
        return 0;
    case WM_CLOSE:
        term_interrupted = true;
        return 0;
    case WM_DESTROY:
        term_win = term_edit = NULL;
        return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

/* The edit control's text in a local heap of its own, as the monitor's. */
static HINSTANCE term_heap(void) {
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT | GMEM_SHARE, 0xF000L);
    if (!h) return gemu_win16_instance;
    void far *p = GlobalLock(h);
    UINT seg = FP_SEG(p);
    if (!p || !LocalInit(seg, 0, (UINT)(GlobalSize(h) - 16))) {
        if (p) GlobalUnlock(h);
        GlobalFree(h);
        return gemu_win16_instance;
    }
    UnlockSegment(seg);
    return (HINSTANCE)seg;
}

bool gemu_terminal_open(const char *title, struct GemuMonitor *mon) {
    static bool registered;
    if (!term_text && !(term_text = malloc(TERM_MAX))) return false;
    if (!registered) {
        WNDCLASS wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc   = gemu_terminal_wndproc;
        wc.hInstance     = gemu_win16_instance;
        wc.hIcon         = LoadIcon(gemu_win16_instance, MAKEINTRESOURCE(1));
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = TERM_CLASS;
        if (!RegisterClass(&wc) && !gemu_win16_previous) return false;
        registered = true;
    }
    term_win = CreateWindow(TERM_CLASS, title, WS_OVERLAPPEDWINDOW,
                            CW_USEDEFAULT, CW_USEDEFAULT,
                            GetSystemMetrics(SM_CXSCREEN) * 9 / 10,
                            GetSystemMetrics(SM_CYSCREEN) * 7 / 10,
                            NULL, NULL, gemu_win16_instance, NULL);
    if (!term_win) return false;
    RECT r;
    GetClientRect(term_win, &r);
    term_edit = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
                             ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                             0, 0, r.right, r.bottom, term_win, (HMENU)1, term_heap(), NULL);
    if (!term_edit) {
        DestroyWindow(term_win);
        return false;
    }
    SendMessage(term_edit, WM_SETFONT, (WPARAM)GetStockObject(ANSI_FIXED_FONT), 0L);
    SendMessage(term_edit, EM_LIMITTEXT, 0xE000, 0L);
    term_edit_proc = (WNDPROC)GetWindowLong(term_edit, GWL_WNDPROC);
    SetWindowLong(term_edit, GWL_WNDPROC, (LONG)(WNDPROC)gemu_terminal_edit_proc);
    term_mon = mon;
    term_len = 0;
    term_shown_from = 1;
    term_line_len = 0;
    term_col = 0;
    term_rx_head = term_rx_tail = 0;
    term_reshow = term_interrupted = false;
    term_open = true;
    ShowWindow(term_win, gemu_win16_show);
    UpdateWindow(term_win);
    SetFocus(term_edit);
    return true;
}

void gemu_terminal_close(void) {
    if (term_win) DestroyWindow(term_win);
    term_open = false;
    term_mon = NULL;
    free(term_text);
    term_text = NULL;
}

void gemu_terminal_write(const unsigned char *p, unsigned n) {
    if (!term_open) return;
    for (; n; n--, p++) {
        unsigned char c = *p;
        if (c == '\n' || c == '\t' || c >= 0x20) term_put((char)c);
        else if (c == 8) term_unput();
        /* \r and the other controls: nothing to show */
    }
}

int gemu_terminal_read(void) {
    if (term_rx_head == term_rx_tail) return -1;
    unsigned char c = term_rxq[term_rx_head];
    term_rx_head = (term_rx_head + 1) % TERM_RXQ;
    return c;
}

bool gemu_terminal_poll(void) {
    if (!term_open) return false;
    gemu_video_win16_poll();
    if (!term_edit) return false;
    if (term_reshow) {
        term_text[term_len] = 0;
        SetWindowText(term_edit, term_text);
        term_reshow = false;
    } else if (term_shown_from <= term_len) {
        /* the edit control's text from term_shown_from on, replaced */
        term_text[term_len] = 0;
        SendMessage(term_edit, EM_SETSEL, 0, MAKELPARAM(term_shown_from, 0x7FFF));
        SendMessage(term_edit, EM_REPLACESEL, 0, (LPARAM)(LPSTR)(term_text + term_shown_from));
    }
    if (term_shown_from <= term_len)
        SendMessage(term_edit, EM_SETSEL, 0, MAKELPARAM(term_len, term_len));
    term_shown_from = term_len + 1;
    return !term_interrupted;
}
