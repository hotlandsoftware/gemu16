/*
 * The monitor, for DOS: GEMU's monitor terminal as a view of its own, as
 * QEMU's monitor console is - Ctrl+Alt+2 (the number after the pictures')
 * shows it, Ctrl+Alt+1 the machine again, which runs meanwhile.  The
 * transcript above (what was typed after "(gemu)", and the answers), the
 * line being typed at the bottom: Enter queues it for the machine, which
 * runs it between frames (gemu_monitor_poll); Up and Down go through the
 * lines typed before, PgUp and PgDn through the transcript.  -monitor stdio
 * (or vc) shows it as the machine starts, -monitor none never; what the
 * monitor says unasked (a breakpoint hit) shows it.  monitor_win16.c's
 * window, on the whole screen.
 */
#include "monitor_priv.h"
#include "gemu/dos.h"
#include "gemu/gemu_display.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINES       300           /* the transcript kept, in screen lines */
#define HISTORY_MAX 16
#define TEXT_ROWS   (DOS_ROWS - 1)
#define ATTR_TEXT   0x07
#define ATTR_LINE   0x0F

static GemuMonitor *the_mon;
static DosView view;
static bool in_views;
static char (*lines)[DOS_COLS + 1];   /* a ring of LINES; the last is being written */
static int  n_lines, last;            /* lines kept; the last one's slot */
static int  scroll;                   /* lines up from the end (PgUp) */
static char input[MON_LINE_MAX];
static unsigned input_len;
static char history[HISTORY_MAX][MON_LINE_MAX];
static int  n_history, browse;

static char *line_at(int back) { return lines[(last - back + LINES) % LINES]; }

static void new_line(void) {
    last = (last + 1) % LINES;
    lines[last][0] = 0;
    if (n_lines < LINES) n_lines++;
}

static void draw(void) {
    if (dos_view_shown() != &view) return;
    uint16_t DOSFAR *cells = dos_text_cells();
    /* (the line being written, if it's empty, isn't shown: the prompt's
     * line is right under the last one) */
    int skip = n_lines && !line_at(0)[0] ? 1 : 0;
    for (int r = 0; r < TEXT_ROWS; r++) {
        int back = TEXT_ROWS - 1 - r + scroll + skip;
        const char *s = back < n_lines ? line_at(back) : "";
        int i = 0;
        for (; s[i] && i < DOS_COLS; i++) cells[r * DOS_COLS + i] = (uint16_t)(ATTR_TEXT << 8 | (uint8_t)s[i]);
        for (; i < DOS_COLS; i++) cells[r * DOS_COLS + i] = ATTR_TEXT << 8 | ' ';
    }
    /* "(gemu) " and the line, its end in sight */
    char shown[DOS_COLS + 1];
    unsigned room = DOS_COLS - 8, from = input_len > room ? input_len - room : 0;
    snprintf(shown, sizeof shown, "(gemu) %s", input + from);
    int i = 0;
    for (; shown[i] && i < DOS_COLS; i++)
        cells[TEXT_ROWS * DOS_COLS + i] = (uint16_t)(ATTR_LINE << 8 | (uint8_t)shown[i]);
    for (int k = i; k < DOS_COLS; k++) cells[TEXT_ROWS * DOS_COLS + k] = ATTR_LINE << 8 | ' ';
    dos_text_cursor(i < DOS_COLS ? i : DOS_COLS - 1, TEXT_ROWS);
}

/* s onto the transcript, wrapped at the screen's width */
static void append(const char *s) {
    if (!lines) {
        if (!(lines = malloc(LINES * sizeof *lines))) return;
        n_lines = 1;
        last = 0;
        lines[0][0] = 0;
    }
    for (; *s; s++) {
        char *l = lines[last];
        size_t n = strlen(l);
        if (*s == '\n') { new_line(); continue; }
        if (*s == '\r') continue;
        if (*s == '\t') {
            do { if (n == DOS_COLS) { new_line(); l = lines[last]; n = 0; } l[n++] = ' '; l[n] = 0; }
            while (n & 7);
            continue;
        }
        if (n == DOS_COLS) { new_line(); l = lines[last]; n = 0; }
        l[n] = *s;
        l[n + 1] = 0;
    }
    draw();
}

/* The monitor's output: onto the transcript.  What it says unasked (a
 * breakpoint hit, between commands: the machine has stopped) shows it. */
static void sink(void *ud, const char *s) {
    GemuMonitor *mon = ud;
    append(s);
    if (!mon->running_cmd && dos_view_shown() != &view) gemu_monitor_window_show(mon);
}

static void submit(void) {
    char line[MON_LINE_MAX];
    snprintf(line, sizeof line, "%s", input);
    input[0] = 0;
    input_len = 0;
    scroll = 0;
    size_t len = strlen(line);
    while (len && (line[len - 1] == ' ' || line[len - 1] == '\t')) line[--len] = 0;
    append("(gemu) ");
    append(line);
    append("\n");
    browse = n_history;
    if (!line[0]) return;
    if (!n_history || strcmp(history[n_history - 1], line) != 0) {
        if (n_history == HISTORY_MAX) {
            memmove(history[0], history[1], sizeof(history[0]) * (HISTORY_MAX - 1));
            n_history--;
        }
        strcpy(history[n_history++], line);
    }
    browse = n_history;
    if (!gemu_monitor_enqueue_command(the_mon, line))
        append("monitor: command queue full, dropped it\n");
}

static void recall(int dir) {
    int b = browse + dir;
    if (b < 0 || b > n_history) return;
    browse = b;
    snprintf(input, sizeof input, "%s", b < n_history ? history[b] : "");
    input_len = (unsigned)strlen(input);
}

static void view_show(DosView *v, int which) {
    (void)v; (void)which;
    if (dos_mode() != 3) dos_set_mode(3);
    if (!lines) append("GEMU monitor - type 'help' for more information\n");
    draw();
}

/* The back log moved by n lines (up: +) */
static void scroll_by(int n) {
    scroll += n;
    if (scroll > n_lines - TEXT_ROWS) scroll = n_lines > TEXT_ROWS ? n_lines - TEXT_ROWS : 0;
    if (scroll < 0) scroll = 0;
}

static void view_key(DosView *v, const DosKeyEvent *ev) {
    (void)v;
    if (!ev->down) return;
    bool ctrl = dos_key_held(VK_CONTROL);
    switch (ev->vk) {
    case VK_RETURN: submit(); break;
    /* the back log: Ctrl+Up/Down a line, Ctrl+PgUp/PgDn a page (QEMU's
     * consoles'), PgUp/PgDn too */
    case VK_UP:     if (ctrl) scroll_by(1); else recall(-1); break;
    case VK_DOWN:   if (ctrl) scroll_by(-1); else recall(1); break;
    case VK_PRIOR:  scroll_by(TEXT_ROWS - 1); break;
    case VK_NEXT:   scroll_by(-(TEXT_ROWS - 1)); break;
    default:
        if (ev->ch == 8) { if (input_len) input[--input_len] = 0; }
        else if (ev->ch >= 0x20 && ev->ch < 0x7F && input_len + 1 < sizeof input) {
            input[input_len++] = (char)ev->ch;
            input[input_len] = 0;
        }
    }
    draw();
}

static void add_view(void) {
    if (in_views) return;
    view.order = DOS_VIEW_MONITOR;
    view.name = "Monitor";
    view.n = 1;
    view.show = view_show;
    view.key = view_key;
    dos_init();
    dos_view_add(&view);
    in_views = true;
}

void gemu_monitor_window_show(GemuMonitor *mon) {
    if (!mon || !gemu_monitor_window_enabled()) return;
    the_mon = mon;
    add_view();
    browse = n_history;
    dos_view_show(&view, 0);
}

void gemu_monitor_start(GemuMonitor *mon) {
    if (!mon || !gemu_monitor_window_enabled()) return;
    the_mon = mon;
    mon_set_sink(mon, sink, mon);
    add_view();
    if (mon_window_mode() > 0) gemu_monitor_window_show(mon);
}

void gemu_monitor_stop(GemuMonitor *mon) {
    if (!mon || mon != the_mon) return;
    mon_set_sink(mon, NULL, NULL);
    if (in_views) dos_view_remove(&view);
    in_views = false;
    the_mon = NULL;
}
