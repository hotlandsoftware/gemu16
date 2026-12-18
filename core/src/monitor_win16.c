/*
 * The monitor window: GEMU's monitor terminal, for Windows 3.1.
 *
 * GEMU's monitor is the terminal it was started from, "(gemu) " prompting
 * for a command and the answers below it.  A Windows 3.1 program has no
 * terminal, so the monitor has a window of its own: the transcript (what
 * was typed after the "(gemu)" prompt, and what the monitor printed), and a
 * line to type in.  Enter queues the line for the machine, which runs it
 * between frames (gemu_monitor_poll); Up and Down go through the lines
 * typed before.  Ctrl+Alt+2 in the machine's window opens it, as QEMU's
 * does its monitor; -monitor stdio (or vc) opens it as the machine starts,
 * -monitor none never.  Closing it doesn't lose the transcript; what the
 * monitor says unasked (a breakpoint hit) opens it.
 */
#include "monitor_priv.h"
#include "gemu/gemu_display.h"
#include "gemu/video_win16.h"
#include <i86.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MON_CLASS     "GemuMonitor"
#define TEXT_MAX      24000u      /* the transcript, at most; then the oldest half goes */
#define HISTORY_MAX   16
#define ID_OUTPUT     1
#define ID_INPUT      2

static GemuMonitor *the_mon;
static HWND   win, output, input, prompt;
static WNDPROC input_proc, output_proc;   /* the edit controls' own */
static char  *text;               /* the transcript, with \r\n */
static unsigned text_len;
static char  *history[HISTORY_MAX];   /* (each as long as it is: 640K in real mode) */
static int    n_history, browse;  /* browse: the line Up/Down is at (n_history: a new one) */
static int    line_h;

/* ── The transcript ──────────────────────────────────────────────────────── */

static void show_text(void) {
    if (!output) return;
    SetWindowText(output, text ? text : "");
    unsigned n = text_len;
    SendMessage(output, EM_SETSEL, 0, MAKELPARAM(n, n));     /* (0: and scroll to it) */
}

/* s, with \n as \r\n, onto the transcript (and the window's) */
static void append(const char *s) {
    static char conv[2 * 2048 + 1];
    unsigned n = 0;
    for (; *s && n + 2 < sizeof(conv); s++) {
        if (*s == '\n') conv[n++] = '\r';
        if (*s != '\r') conv[n++] = *s;
    }
    conv[n] = 0;
    if (!n) return;
    if (!text && !(text = malloc(TEXT_MAX + 1))) return;
    bool trimmed = false;
    if (text_len + n > TEXT_MAX) {
        /* the oldest lines go, half the transcript */
        unsigned cut = text_len / 2;
        while (cut < text_len && text[cut] != '\n') cut++;
        if (cut < text_len) cut++;
        if (text_len + n - cut > TEXT_MAX) cut = text_len;
        memmove(text, text + cut, text_len - cut);
        text_len -= cut;
        trimmed = true;
    }
    if (n > TEXT_MAX) n = TEXT_MAX;
    memcpy(text + text_len, conv, n);
    text_len += n;
    text[text_len] = 0;
    if (!output) return;
    if (trimmed) {
        show_text();
    } else {
        SendMessage(output, EM_SETSEL, 0, MAKELPARAM(0xFFFF, 0xFFFF));
        SendMessage(output, EM_REPLACESEL, 0, (LPARAM)(const char far *)conv);
    }
}

/* The monitor's output: onto the transcript.  What it says unasked (a
 * breakpoint hit, between commands: the machine has stopped) brings the
 * window up, ready for the next command. */
static void sink(void *ud, const char *s) {
    GemuMonitor *mon = ud;
    append(s);
    if (!mon->running_cmd && !win) gemu_monitor_window_show(mon);
}

/* ── The line typed ──────────────────────────────────────────────────────── */

static void submit(void) {
    char line[MON_LINE_MAX];
    GetWindowText(input, line, sizeof(line));
    SetWindowText(input, "");
    size_t len = strlen(line);
    while (len && (line[len - 1] == ' ' || line[len - 1] == '\t')) line[--len] = 0;
    append("(gemu) ");
    append(line);
    append("\n");
    browse = n_history;
    if (!line[0]) return;
    if (!n_history || strcmp(history[n_history - 1], line) != 0) {
        char *copy = strdup(line);
        if (copy) {
            if (n_history == HISTORY_MAX) {
                free(history[0]);
                memmove(&history[0], &history[1], sizeof(history[0]) * (HISTORY_MAX - 1));
                n_history--;
            }
            history[n_history++] = copy;
        }
    }
    browse = n_history;
    if (!gemu_monitor_enqueue_command(the_mon, line))
        append("monitor: command queue full, dropped it\n");
}

static void recall(int dir) {
    int b = browse + dir;
    if (b < 0 || b > n_history) return;
    browse = b;
    SetWindowText(input, b < n_history ? history[b] : "");
    unsigned n = (unsigned)GetWindowTextLength(input);
    SendMessage(input, EM_SETSEL, 0, MAKELPARAM(n, n));
}

LRESULT CALLBACK __export gemu_monitor_input_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) { submit(); return 0; }
        if (wp == VK_UP)     { recall(-1); return 0; }
        if (wp == VK_DOWN)   { recall(1); return 0; }
    }
    if (msg == WM_CHAR && (wp == '\r' || wp == '\n')) return 0;     /* (no beep) */
    return CallWindowProc((FARPROC)input_proc, hwnd, msg, wp, lp);
}

/* Typing in the transcript (clicked to select from it) is for the line. */
LRESULT CALLBACK __export gemu_monitor_output_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CHAR && (wp >= ' ' || wp == '\r' || wp == '\b') && input) {
        SetFocus(input);
        if (wp == '\r') submit();
        else             SendMessage(input, WM_CHAR, wp, lp);
        return 0;
    }
    return CallWindowProc((FARPROC)output_proc, hwnd, msg, wp, lp);
}

/* ── The window ──────────────────────────────────────────────────────────── */

static void layout(int w, int h) {
    int prompt_w = 7 * (line_h - 6) / 2 + 4;     /* "(gemu) " in the fixed font, roughly */
    TEXTMETRIC tm;
    HDC dc = GetDC(prompt);
    if (dc) {
        HFONT old = (HFONT)SelectObject(dc, GetStockObject(ANSI_FIXED_FONT));
        GetTextMetrics(dc, &tm);
        SelectObject(dc, old);
        ReleaseDC(prompt, dc);
        prompt_w = 7 * tm.tmAveCharWidth + 4;
    }
    MoveWindow(output, 0, 0, w, h - line_h, TRUE);
    MoveWindow(prompt, 2, h - line_h + 3, prompt_w, line_h - 6, TRUE);
    MoveWindow(input, prompt_w + 2, h - line_h + 1, w - prompt_w - 3, line_h - 2, TRUE);
}

LRESULT CALLBACK __export gemu_monitor_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        if (output) layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_SETFOCUS:
    case WM_ACTIVATE:
        if (input && (msg == WM_SETFOCUS || wp != WA_INACTIVE)) SetFocus(input);
        return msg == WM_SETFOCUS ? 0 : DefWindowProc(hwnd, msg, wp, lp);
    case WM_DESTROY:
        win = output = input = prompt = 0;
        return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

/* The transcript's edit control keeps its text in a local heap: its own
 * segment, not the program's (DGROUP has no room for it). */
static HINSTANCE own_heap(void) {
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT | GMEM_SHARE, 0xF000L);
    if (!h) return gemu_win16_instance;
    void far *p = GlobalLock(h);
    UINT seg = FP_SEG(p);
    if (!p || !LocalInit(seg, 0, (UINT)(GlobalSize(h) - 16))) {
        if (p) GlobalUnlock(h);
        GlobalFree(h);
        return gemu_win16_instance;
    }
#ifndef GEMU_REALMODE
    UnlockSegment(seg);           /* (real mode would move it: the edit control keeps its address) */
#endif
    return (HINSTANCE)seg;
}

void gemu_monitor_window_show(GemuMonitor *mon) {
    if (!mon || !gemu_monitor_window_enabled()) return;
    the_mon = mon;
    if (win) {
        if (IsIconic(win)) ShowWindow(win, SW_RESTORE);
        SetActiveWindow(win);
        SetFocus(input);
        return;
    }
    static bool registered;
    if (!registered) {
        WNDCLASS wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc   = gemu_monitor_wndproc;
        wc.hInstance     = gemu_win16_instance;
        wc.hIcon         = LoadIcon(gemu_win16_instance, MAKEINTRESOURCE(1));
        wc.hCursor       = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = MON_CLASS;
        /* (fails if another copy of GEMU has: classes are the program's) */
        if (!RegisterClass(&wc) && !gemu_win16_previous) return;
        registered = true;
    }

    char title[128];
    gemu_window_title(title, sizeof(title), "Monitor", false);
    HWND owner = GetActiveWindow();
    int cw = GetSystemMetrics(SM_CXSCREEN), ch = GetSystemMetrics(SM_CYSCREEN);
    win = CreateWindow(MON_CLASS, title, WS_OVERLAPPEDWINDOW,
                       cw / 20, ch / 6, cw * 9 / 10, ch * 2 / 3,
                       owner, 0, gemu_win16_instance, NULL);
    if (!win) return;
    HFONT font = (HFONT)GetStockObject(ANSI_FIXED_FONT);
    TEXTMETRIC tm;
    HDC dc = GetDC(win);
    HFONT old = (HFONT)SelectObject(dc, font);
    GetTextMetrics(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(win, dc);
    line_h = tm.tmHeight + tm.tmExternalLeading + 8;

    output = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_BORDER |
                          ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                          0, 0, 0, 0, win, (HMENU)ID_OUTPUT, own_heap(), NULL);
    prompt = CreateWindow("STATIC", "(gemu)", WS_CHILD | WS_VISIBLE | SS_LEFT,
                          0, 0, 0, 0, win, 0, gemu_win16_instance, NULL);
    input = CreateWindow("EDIT", "", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                         0, 0, 0, 0, win, (HMENU)ID_INPUT, gemu_win16_instance, NULL);
    if (!output || !prompt || !input) {
        DestroyWindow(win);
        return;
    }
    SendMessage(output, WM_SETFONT, (WPARAM)font, 0L);
    SendMessage(prompt, WM_SETFONT, (WPARAM)font, 0L);
    SendMessage(input, WM_SETFONT, (WPARAM)font, 0L);
    SendMessage(output, EM_LIMITTEXT, 0xE000, 0L);
    SendMessage(input, EM_LIMITTEXT, MON_LINE_MAX - 1, 0L);
    input_proc = (WNDPROC)GetWindowLong(input, GWL_WNDPROC);
    SetWindowLong(input, GWL_WNDPROC, (LONG)(WNDPROC)gemu_monitor_input_proc);
    output_proc = (WNDPROC)GetWindowLong(output, GWL_WNDPROC);
    SetWindowLong(output, GWL_WNDPROC, (LONG)(WNDPROC)gemu_monitor_output_proc);

    RECT r;
    GetClientRect(win, &r);
    layout(r.right, r.bottom);
    if (!text_len) append("GEMU monitor - type 'help' for more information\n");
    show_text();
    browse = n_history;
    ShowWindow(win, SW_SHOWNORMAL);
    UpdateWindow(win);
    SetFocus(input);
}

void gemu_monitor_start(GemuMonitor *mon) {
    if (!mon || !gemu_monitor_window_enabled()) return;
    the_mon = mon;
    mon_set_sink(mon, sink, mon);
    if (mon_window_mode() > 0) gemu_monitor_window_show(mon);
}

void gemu_monitor_stop(GemuMonitor *mon) {
    if (!mon || mon != the_mon) return;
    mon_set_sink(mon, NULL, NULL);
    if (win) DestroyWindow(win);
    the_mon = NULL;
}
