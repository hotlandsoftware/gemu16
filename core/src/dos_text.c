/* Text screens for the DOS programs: see dos_text.h. */
#include "dos_text.h"
#include <direct.h>
#include <dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Drawing ─────────────────────────────────────────────────────────────── */

void dos_text_fill(int x, int y, int w, int h, char c, uint8_t attr) {
    uint16_t DOSFAR *cells = dos_text_cells();
    uint16_t cell = (uint16_t)(attr << 8 | (uint8_t)c);
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            if (i >= 0 && i < DOS_COLS && j >= 0 && j < DOS_ROWS) cells[j * DOS_COLS + i] = cell;
}

void dos_text_clear(uint8_t attr) { dos_text_fill(0, 0, DOS_COLS, DOS_ROWS, ' ', attr); }

void dos_text_put(int x, int y, const char *s, int max, uint8_t attr) {
    uint16_t DOSFAR *cells = dos_text_cells();
    if (y < 0 || y >= DOS_ROWS) return;
    for (int n = 0; *s && (max < 0 || n < max); s++, x++, n++)
        if (x >= 0 && x < DOS_COLS) cells[y * DOS_COLS + x] = (uint16_t)(attr << 8 | (uint8_t)*s);
}

void dos_text_box(int x, int y, int w, int h, const char *title, uint8_t attr) {
    uint16_t DOSFAR *cells = dos_text_cells();
    dos_text_fill(x, y, w, h, ' ', attr);
    for (int i = x + 1; i < x + w - 1; i++) {
        cells[y * DOS_COLS + i] = (uint16_t)(attr << 8 | 0xCD);
        cells[(y + h - 1) * DOS_COLS + i] = (uint16_t)(attr << 8 | 0xCD);
    }
    for (int j = y + 1; j < y + h - 1; j++) {
        cells[j * DOS_COLS + x] = (uint16_t)(attr << 8 | 0xBA);
        cells[j * DOS_COLS + x + w - 1] = (uint16_t)(attr << 8 | 0xBA);
    }
    cells[y * DOS_COLS + x] = (uint16_t)(attr << 8 | 0xC9);
    cells[y * DOS_COLS + x + w - 1] = (uint16_t)(attr << 8 | 0xBB);
    cells[(y + h - 1) * DOS_COLS + x] = (uint16_t)(attr << 8 | 0xC8);
    cells[(y + h - 1) * DOS_COLS + x + w - 1] = (uint16_t)(attr << 8 | 0xBC);
    if (title && *title) {
        int n = (int)strlen(title);
        if (n > w - 4) n = w - 4;
        int tx = x + (w - n - 2) / 2;
        dos_text_put(tx, y, " ", 1, attr);
        dos_text_put(tx + 1, y, title, n, DOS_ATTR_TITLE);
        dos_text_put(tx + 1 + n, y, " ", 1, attr);
    }
}

void dos_text_key(DosKeyEvent *ev) {
    for (;;) {
        dos_idle();
        while (dos_key_next(ev))
            if (ev->down) return;
    }
}

/* ── Modal screens ───────────────────────────────────────────────────────── */

static int depth;

void dos_text_begin(void) {
    if (depth++ == 0 && dos_mode() != 3) dos_set_mode(3);
    dos_text_cursor(-1, -1);
}

void dos_text_end(void) {
    if (--depth == 0) {
        if (dos_view_shown()) dos_view_redraw();
        else dos_text_clear(DOS_ATTR_SCREEN);
    }
}

/* text's lines, wrapped at width: their starts and lengths */
#define MAX_LINES 20
static int wrap(const char *text, int width, const char **starts, int *lens) {
    int n = 0;
    while (*text && n < MAX_LINES) {
        int len = 0, brk = -1;
        while (text[len] && text[len] != '\n' && len < width) {
            if (text[len] == ' ') brk = len;
            len++;
        }
        if (text[len] && text[len] != '\n' && brk > 0) len = brk;
        starts[n] = text;
        lens[n++] = len;
        text += len;
        if (*text == '\n' || *text == ' ') text++;
    }
    return n;
}

/* The box for text, centred: its lines drawn; its inner top-left back */
static void text_box(const char *title, const char *text, int extra_h, int min_w,
                     int *bx, int *by, int *bw, int *bh) {
    const char *starts[MAX_LINES];
    int lens[MAX_LINES];
    int n = wrap(text, DOS_COLS - 8, starts, lens);
    int w = min_w;
    for (int i = 0; i < n; i++)
        if (lens[i] > w) w = lens[i];
    if (title && (int)strlen(title) + 4 > w) w = (int)strlen(title) + 4;
    if (w > DOS_COLS - 8) w = DOS_COLS - 8;
    *bw = w + 4;
    *bh = n + 2 + extra_h;
    *bx = (DOS_COLS - *bw) / 2;
    *by = (DOS_ROWS - *bh) / 2;
    dos_text_box(*bx, *by, *bw, *bh, title, DOS_ATTR_BOX);
    for (int i = 0; i < n; i++) dos_text_put(*bx + 2, *by + 1 + i, starts[i], lens[i], DOS_ATTR_BOX);
}

void dos_message(const char *title, const char *text) {
    int x, y, w, h;
    dos_text_begin();
    text_box(title, text, 2, 8, &x, &y, &w, &h);
    dos_text_put(x + (w - 6) / 2, y + h - 2, " OK ", -1, DOS_ATTR_SEL);
    for (;;) {
        DosKeyEvent ev;
        dos_text_key(&ev);
        if (ev.vk == VK_RETURN || ev.vk == VK_ESCAPE || ev.vk == VK_SPACE) break;
    }
    dos_text_end();
}

bool dos_yes_no(const char *title, const char *text) {
    int x, y, w, h;
    bool yes = true;
    dos_text_begin();
    text_box(title, text, 2, 16, &x, &y, &w, &h);
    for (;;) {
        int bx = x + (w - 16) / 2;
        dos_text_put(bx, y + h - 2, " Yes ", -1, yes ? DOS_ATTR_SEL : DOS_ATTR_BOX);
        dos_text_put(bx + 10, y + h - 2, " No ", -1, yes ? DOS_ATTR_BOX : DOS_ATTR_SEL);
        DosKeyEvent ev;
        dos_text_key(&ev);
        if (ev.ch == 'y' || ev.ch == 'Y') { yes = true; break; }
        if (ev.ch == 'n' || ev.ch == 'N' || ev.vk == VK_ESCAPE) { yes = false; break; }
        if (ev.vk == VK_RETURN) break;
        if (ev.vk == VK_LEFT || ev.vk == VK_RIGHT || ev.vk == VK_TAB) yes = !yes;
    }
    dos_text_end();
    return yes;
}

bool dos_input_line(const char *title, const char *prompt, char *buf, size_t len) {
    int x, y, w, h;
    bool ok = false;
    dos_text_begin();
    text_box(title, prompt ? prompt : "", 2, 60, &x, &y, &w, &h);
    int fw = w - 4;
    size_t n = strlen(buf);
    for (;;) {
        int from = (int)n >= fw ? (int)n - fw + 1 : 0;
        dos_text_fill(x + 2, y + h - 2, fw, 1, ' ', DOS_ATTR_SEL);
        dos_text_put(x + 2, y + h - 2, buf + from, fw, DOS_ATTR_SEL);
        dos_text_cursor(x + 2 + (int)n - from, y + h - 2);
        DosKeyEvent ev;
        dos_text_key(&ev);
        if (ev.vk == VK_RETURN) { ok = true; break; }
        if (ev.vk == VK_ESCAPE) break;
        if (ev.ch == 8) { if (n) buf[--n] = 0; }
        else if (ev.ch >= 0x20 && ev.ch < 0x7F && n + 1 < len) { buf[n++] = (char)ev.ch; buf[n] = 0; }
    }
    dos_text_cursor(-1, -1);
    dos_text_end();
    return ok;
}

int dos_choose(const char *title, const char *prompt, const char *const *items, int n, int sel) {
    const char *p = prompt && *prompt ? prompt : " ";
    int x, y, w, h;
    int rows = n < 14 ? n : 14;
    if (rows < 1) rows = 1;
    int width = 20;
    for (int i = 0; i < n; i++)
        if ((int)strlen(items[i]) > width) width = (int)strlen(items[i]);
    if (width > DOS_COLS - 12) width = DOS_COLS - 12;
    dos_text_begin();
    text_box(title, p, rows + 1, width + 2, &x, &y, &w, &h);
    if (sel < 0 || sel >= n) sel = 0;
    int top = 0;
    for (;;) {
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        for (int r = 0; r < rows; r++) {
            int i = top + r;
            uint8_t a = i == sel ? DOS_ATTR_SEL : DOS_ATTR_BOX;
            dos_text_fill(x + 2, y + h - 1 - rows + r, w - 4, 1, ' ', a);
            if (i < n) dos_text_put(x + 3, y + h - 1 - rows + r, items[i], w - 6, a);
        }
        if (!n) { dos_text_put(x + 3, y + h - 1 - rows, "(none)", -1, DOS_ATTR_BOX); }
        DosKeyEvent ev;
        dos_text_key(&ev);
        switch (ev.vk) {
        case VK_UP:     if (sel > 0) sel--; break;
        case VK_DOWN:   if (sel < n - 1) sel++; break;
        case VK_PRIOR:  sel = sel > rows ? sel - rows : 0; break;
        case VK_NEXT:   sel = sel + rows < n ? sel + rows : n - 1; break;
        case VK_HOME:   sel = 0; break;
        case VK_END:    sel = n - 1; break;
        case VK_ESCAPE: dos_text_end(); return -1;
        case VK_RETURN:
            if (n) { dos_text_end(); return sel; }
            break;
        default:
            /* a letter: the next item starting with it */
            if (ev.ch > 0x20 && ev.ch < 0x7F)
                for (int k = 1; k <= n; k++) {
                    int i = (sel + k) % n;
                    char a = items[i][0], b = (char)ev.ch;
                    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
                    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
                    if (a == b) { sel = i; break; }
                }
        }
    }
}

/* ── Files ───────────────────────────────────────────────────────────────── */

#define MAX_FILES 400
#define TYPE_ONE  "[ Type a file name ]"

static int by_name(const void *a, const void *b) {
    const char *x = *(const char *const *)a, *y = *(const char *const *)b;
    bool dx = x[strlen(x) - 1] == '\\', dy = y[strlen(y) - 1] == '\\';
    if (dx != dy) return dx ? -1 : 1;           /* directories first */
    return strcmp(x, y);
}

static const DosChooserUi text_ui = { dos_choose, dos_input_line };

bool dos_choose_file(const char *title, char *path, size_t len) {
    return dos_choose_file_with(&text_ui, title, path, len);
}

bool dos_choose_file_with(const DosChooserUi *ui, const char *title, char *path, size_t len) {
    char dir[144];
    if (!getcwd(dir, sizeof dir)) strcpy(dir, ".");
    char **names = malloc(MAX_FILES * sizeof *names);
    char *pool = malloc(MAX_FILES * 14);
    if (!names || !pool) { free(names); free(pool); return false; }
    bool ok = false;
    for (;;) {
        int n = 0;
        names[n++] = TYPE_ONE;
        char pat[160];
        snprintf(pat, sizeof pat, "%s%s*.*", dir, dir[strlen(dir) - 1] == '\\' ? "" : "\\");
        struct find_t f;
        unsigned r = _dos_findfirst(pat, _A_SUBDIR | _A_RDONLY | _A_ARCH, &f);
        while (!r && n < MAX_FILES) {
            if (strcmp(f.name, ".") != 0) {
                char *s = pool + (n - 1) * 14;
                snprintf(s, 14, "%s%s", f.name, f.attrib & _A_SUBDIR ? "\\" : "");
                names[n++] = s;
            }
            r = _dos_findnext(&f);
        }
        _dos_findclose(&f);
        qsort(names + 1, (size_t)(n - 1), sizeof *names, by_name);
        int pick = ui->choose(title, dir, (const char *const *)names, n, n > 1 ? 1 : 0);
        if (pick < 0) break;
        if (pick == 0) {
            path[0] = 0;
            if (ui->input_line(title, "File name:", path, len) && path[0]) { ok = true; break; }
            continue;
        }
        const char *name = names[pick];
        size_t k = strlen(name);
        if (name[k - 1] == '\\') {
            if (strcmp(name, "..\\") == 0) {
                char *cut = strrchr(dir, '\\');
                if (cut && cut > dir && cut[-1] != ':') *cut = 0;
                else if (cut) cut[1] = 0;
            } else {
                size_t d = strlen(dir);
                if (d + k + 1 < sizeof dir) {
                    if (dir[d - 1] != '\\') dir[d++] = '\\';
                    memcpy(dir + d, name, k - 1);
                    dir[d + k - 1] = 0;
                }
            }
            continue;
        }
        snprintf(path, len, "%s%s%s", dir, dir[strlen(dir) - 1] == '\\' ? "" : "\\", name);
        ok = true;
        break;
    }
    free(names);
    free(pool);
    return ok;
}
