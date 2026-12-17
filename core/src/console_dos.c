/*
 * Printed text for a DOS program: see gemu/console.h.  What's printed goes
 * to the screen while it's DOS's (before the machine's picture, and after);
 * meanwhile it's kept, and printed as the program ends (gemu_console_show),
 * in the order it came - the Windows programs' output window.  The
 * terminal (gemu_terminal_open) is a view of its own: 80x25, Ctrl+C ends
 * it, as closing its window does in Windows.
 */
#include "gemu/console.h"
#include "gemu/dos.h"
#include "gemu/monitor.h"
#include "dos_text.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT_MAX 16000u

static char *kept;                /* printed while the screen wasn't DOS's */
static unsigned kept_len;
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

/* The screen is DOS's: nothing of ours on it */
static bool screen_free(void) {
    return !dos_view_shown() && (dos_mode() == -1 || dos_mode() == 3);
}

static void emit(const char *s, bool err) {
    if (screen_free()) {
        fputs(s, err ? stderr : stdout);
        return;
    }
    if (!kept && !(kept = malloc(OUT_MAX))) return;
    for (; *s && kept_len + 1 < OUT_MAX; s++) kept[kept_len++] = *s;
    kept[kept_len] = 0;
}

static char line[1600];           /* gemu_out's and gemu_err's: the stack is small */

void gemu_out(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log_line(line);
    if (tap) { tap(line, false, tap_ud); return; }
    emit(line, false);
}

void gemu_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log_line(line);
    if (tap) { tap(line, true, tap_ud); return; }
    emit(line, true);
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

bool gemu_ask_yes_no(const char *title, const char *text) {
    return dos_yes_no(title, text);
}

/* The program's done: the screen DOS's again, and what was kept on it */
void gemu_console_show(void) {
    dos_shutdown();
    if (kept_len) fputs(kept, stdout);
    free(kept);
    kept = NULL;
    kept_len = 0;
}

void gemu_exit(int code) {
    gemu_console_show();
    exit(code);
}

/* ── The terminal (gemu_terminal_open) ───────────────────────────────────── */

#define TERM_LINE 256
#define TERM_RXQ  512

static DosView term_view;
static bool term_open, term_interrupted, term_dirty;
static uint16_t *term_cells;      /* DOS_COLS x DOS_ROWS, as the screen's */
static int term_x, term_y;
static char term_line[TERM_LINE]; /* being typed: echoed, not yet sent */
static unsigned term_line_len;
static unsigned char term_rxq[TERM_RXQ];
static unsigned term_rx_head, term_rx_tail;

static void term_scroll(void) {
    memmove(term_cells, term_cells + DOS_COLS, (DOS_ROWS - 1) * DOS_COLS * sizeof *term_cells);
    for (int i = 0; i < DOS_COLS; i++) term_cells[(DOS_ROWS - 1) * DOS_COLS + i] = 0x0720;
}

static void term_put(char c) {
    term_dirty = true;
    if (c == '\n') {
        term_x = 0;
        if (++term_y == DOS_ROWS) { term_y--; term_scroll(); }
        return;
    }
    if (c == '\t') {
        do term_put(' '); while (term_x & 7);
        return;
    }
    if (term_x == DOS_COLS) term_put('\n');      /* the line's full: on the next */
    term_cells[term_y * DOS_COLS + term_x++] = (uint16_t)(0x0700 | (uint8_t)c);
}

static void term_unput(void) {
    if (!term_x) return;
    term_cells[term_y * DOS_COLS + --term_x] = 0x0720;
    term_dirty = true;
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

static void term_draw(void) {
    if (dos_view_shown() != &term_view) return;
    uint16_t DOSFAR *cells = dos_text_cells();
    for (unsigned i = 0; i < DOS_COLS * DOS_ROWS; i++) cells[i] = term_cells[i];
    dos_text_cursor(term_x < DOS_COLS ? term_x : DOS_COLS - 1, term_y);
    term_dirty = false;
}

static void term_show(DosView *v, int which) {
    (void)v; (void)which;
    if (dos_mode() != 3) dos_set_mode(3);
    term_draw();
}

static void term_view_key(DosView *v, const DosKeyEvent *ev) {
    (void)v;
    if (ev->down && ev->ch) term_key(ev->ch);
}

bool gemu_terminal_open(const char *title, struct GemuMonitor *mon) {
    (void)title; (void)mon;
    if (!term_cells && !(term_cells = malloc(DOS_COLS * DOS_ROWS * sizeof *term_cells))) return false;
    for (unsigned i = 0; i < DOS_COLS * DOS_ROWS; i++) term_cells[i] = 0x0720;
    term_x = term_y = 0;
    term_line_len = 0;
    term_rx_head = term_rx_tail = 0;
    term_interrupted = false;
    term_open = true;
    dos_init();
    term_view.order = DOS_VIEW_TERMINAL;
    term_view.n = 1;
    term_view.name = "Terminal";
    term_view.show = term_show;
    term_view.key = term_view_key;
    dos_view_add(&term_view);
    dos_view_show(&term_view, 0);
    return true;
}

void gemu_terminal_close(void) {
    if (!term_open) return;
    term_open = false;
    dos_view_remove(&term_view);
    free(term_cells);
    term_cells = NULL;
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
    dos_pump();
    if (term_dirty) term_draw();
    return !term_interrupted;
}
