/* Printed text for a Windows program: see gemu/console.h. */
#include "gemu/console.h"
#include "gemu/video_win16.h"
#include "list_dialog_win16.h"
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
    wc.hIcon         = GEMU_WIN16_ICON();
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
    return gemu_win16_message_box(NULL, text, title, MB_YESNO | MB_ICONINFORMATION | MB_TASKMODAL) == IDYES;
}

void gemu_console_show(void) {
    if (err_len && err_len <= ERR_BOX_MAX && err_lines <= ERR_BOX_LINES) {
        gemu_win16_message_box(NULL, err_text, "GEMU", MB_OK | MB_ICONEXCLAMATION | MB_TASKMODAL);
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
