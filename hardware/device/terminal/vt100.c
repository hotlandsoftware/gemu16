/*
 * vt100.c - a DEC VT100 terminal window (terminal/vt100.h): GEMU's, its
 * escape parser as there, its native Windows window for Windows 3.1.
 *
 * The picture is a memory DC the cells are drawn into, copied to the window
 * on WM_PAINT.  GEMU draws the special graphics set as Unicode text; 3.1's
 * GDI has no Unicode, so the cells are drawn: lines for the box pieces and
 * scan lines, a diamond, a checkerboard, the control pictures as two small
 * letters, the math signs in the Symbol font and the rest from Windows'
 * own character set.
 *
 * (DOS: the terminal is a view, 80x25 text - its 24 lines and a title -
 * after the monitor's, Ctrl+Alt+3 as QEMU's serial0; the colours the
 * nearest of the text mode's 16, the special graphics set CP437's.)
 */
#ifdef GEMU_DOS
#include "gemu/dos.h"
#else
#include "gemu/video_win16.h"       /* first: windows.h's NULL, for its handles */
#endif
#include "terminal/vt100.h"
#include "gemu/gemu_display.h"
#include "gemu/console.h"
#include "gemu/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct { uint8_t r, g, b, a; } VtColor;

/* ── Terminal geometry ───────────────────────────────────────────────────── */

#define VT100_COLS       80
#define VT100_LINES      24
#define CELL_W           12
#define CELL_H           24
#define BORDER           10
#define WIN_W            (VT100_COLS  * CELL_W + 2 * BORDER)   /* 980 */
#define WIN_H            (VT100_LINES * CELL_H + 2 * BORDER)   /* 596 */
#define FONT_SIZE_PT     15
#define BLINK_MS         500u

/* ── Style bits ──────────────────────────────────────────────────────────── */

#define VT_BOLD      0x01u
#define VT_UNDERLINE 0x02u
#define VT_BLINK     0x04u
#define VT_REVERSE   0x08u
#define VT_STRIKE    0x10u

/* ── Charset codes ───────────────────────────────────────────────────────── */

typedef enum { CS_ASCII = 0, CS_GRAPHICS, CS_UK } VtCharset;

/* ── Parser states ───────────────────────────────────────────────────────── */

typedef enum {
    STATE_NORMAL = 0,
    STATE_ESCAPE,
    STATE_CSI,
    STATE_CSI_PARAM,
    STATE_CHARSET_DESIGNATE,
} VtState;

/* ── ANSI colour table ───────────────────────────────────────────────────── */

static const VtColor ansi_colors[16] = {
    {  0,   0,   0, 255},   /* 0 black         */
    {187,   0,   0, 255},   /* 1 dark red       */
    {  0, 187,   0, 255},   /* 2 dark green     */
    {229, 229,  16, 255},   /* 3 dark yellow    */
    {  0,   0, 187, 255},   /* 4 dark blue      */
    {187,   0, 187, 255},   /* 5 dark magenta   */
    {  0, 187, 187, 255},   /* 6 dark cyan      */
    {229, 229, 229, 255},   /* 7 light gray     */
    { 85,  85,  85, 255},   /* 8 dark gray      */
    {255,  85,  85, 255},   /* 9 bright red     */
    { 85, 255,  85, 255},   /* 10 bright green  */
    {255, 255,  85, 255},   /* 11 bright yellow */
    { 85,  85, 255, 255},   /* 12 bright blue   */
    {255,  85, 255, 255},   /* 13 bright magenta*/
    { 85, 255, 255, 255},   /* 14 bright cyan   */
    {255, 255, 255, 255},   /* 15 white         */
};

/* Default colors: green-on-black matching reference InitFColor = $89FDAF */
static const VtColor default_fg = {0xAF, 0xFD, 0x89, 0xFF};
static const VtColor default_bg = {0x00, 0x00, 0x00, 0xFF};

/* ── Key ring buffer ────────────────────────────────────────────────────── */

#define KEY_BUF_SIZE 256

/* ── Main state struct ───────────────────────────────────────────────────── */

struct Vt100State {
#ifdef GEMU_DOS
    DosView  view;
    char     title[80];
#else
    HWND     hwnd;
    HFONT    hfont, hsymbol, hsmall, old_font;  /* Courier New; Symbol for the math signs, a small one for the control pictures */
    HDC      memdc;               /* the picture, copied to the window */
    HBITMAP  bmp, old_bmp;
#endif
    int      font_h;

    /* Screen buffers [line][col] (0-indexed) */
    char      text   [VT100_LINES][VT100_COLS];
    VtColor fcolor [VT100_LINES][VT100_COLS];
    VtColor bcolor [VT100_LINES][VT100_COLS];
    uint8_t   style  [VT100_LINES][VT100_COLS];
    VtCharset charset[VT100_LINES][VT100_COLS];
    bool      dirty  [VT100_LINES][VT100_COLS];
    bool      full_redraw;

    /* Cursor */
    int  cur_line, cur_col;   /* 0-indexed */
    bool cursor_visible;
    bool cursor_on;           /* current blink state */
    uint32_t last_blink_ms;

    /* Parser */
    VtState state;
    int     csi_params[16];
    int     csi_param_count;
    bool    dec_private;
    bool    designating_g0;

    /* Character sets */
    VtCharset charset_g0, charset_g1;
    bool      invoking_g1;
    bool      use_graphics;

    /* Scroll region (0-indexed, inclusive) */
    int scroll_top, scroll_bottom;

    /* Origin mode */
    bool dec_origin_mode;

    /* Saved cursor */
    int saved_line, saved_col;

    /* Current render attributes */
    VtColor cur_fg, cur_bg;
    uint8_t   cur_style;

    /* Default colors */
    VtColor def_fg, def_bg;

    /* Key buffer */
    uint8_t  key_buf[KEY_BUF_SIZE];
    int      key_head, key_tail;  /* circular: head=write, tail=read */

    /* Forwarded chars: text typed in the *host* (KIM-1) window that we
     * intercepted from SDL_TEXTINPUT but cannot push back via SDL_PushEvent
     * (crashes on SDL3-compat).  The machine drains this after each poll. */
    uint8_t  fwd_buf[KEY_BUF_SIZE];
    int      fwd_head, fwd_tail;

    /* DSR response queue */
    char     resp_buf[64];
    int      resp_len, resp_pos;

    /* Flags */
    bool should_quit;

    /* Font ascent for glyph baseline */
    int font_ascent;
};

/* ── Key buffer helpers ──────────────────────────────────────────────────── */

static void key_push(Vt100State *t, uint8_t ch) {
    int next = (t->key_head + 1) & (KEY_BUF_SIZE - 1);
    if (next != t->key_tail) {
        t->key_buf[t->key_head] = ch;
        t->key_head = next;
    }
}

static void key_push_str(Vt100State *t, const char *s) {
    while (*s) key_push(t, (uint8_t)*s++);
}


/* ── Screen helpers ──────────────────────────────────────────────────────── */

static void clear_line_range(Vt100State *t, int line, int c0, int c1) {
    for (int c = c0; c <= c1 && c < VT100_COLS; c++) {
        t->text   [line][c] = ' ';
        t->fcolor [line][c] = t->cur_fg;
        t->bcolor [line][c] = t->cur_bg;
        t->style  [line][c] = t->cur_style;
        t->charset[line][c] = CS_ASCII;
        t->dirty  [line][c] = true;
    }
}

static void clear_screen_range(Vt100State *t, int l0, int l1) {
    for (int l = l0; l <= l1 && l < VT100_LINES; l++)
        clear_line_range(t, l, 0, VT100_COLS - 1);
}

static void scroll_up_region(Vt100State *t) {
    int top = t->scroll_top, bot = t->scroll_bottom;
    for (int l = top; l < bot; l++) {
        memcpy(t->text   [l], t->text   [l+1], VT100_COLS);
        memcpy(t->fcolor [l], t->fcolor [l+1], VT100_COLS * sizeof(VtColor));
        memcpy(t->bcolor [l], t->bcolor [l+1], VT100_COLS * sizeof(VtColor));
        memcpy(t->style  [l], t->style  [l+1], VT100_COLS);
        memcpy(t->charset[l], t->charset[l+1], VT100_COLS * sizeof(VtCharset));
    }
    clear_line_range(t, bot, 0, VT100_COLS - 1);
    t->full_redraw = true;
}

static void scroll_down_region(Vt100State *t) {
    int top = t->scroll_top, bot = t->scroll_bottom;
    for (int l = bot; l > top; l--) {
        memcpy(t->text   [l], t->text   [l-1], VT100_COLS);
        memcpy(t->fcolor [l], t->fcolor [l-1], VT100_COLS * sizeof(VtColor));
        memcpy(t->bcolor [l], t->bcolor [l-1], VT100_COLS * sizeof(VtColor));
        memcpy(t->style  [l], t->style  [l-1], VT100_COLS);
        memcpy(t->charset[l], t->charset[l-1], VT100_COLS * sizeof(VtCharset));
    }
    clear_line_range(t, top, 0, VT100_COLS - 1);
    t->full_redraw = true;
}

/* ── Cursor movement helpers ─────────────────────────────────────────────── */

static void clamp_cursor(Vt100State *t) {
    if (t->cur_line < 0) t->cur_line = 0;
    if (t->cur_line >= VT100_LINES) t->cur_line = VT100_LINES - 1;
    if (t->cur_col  < 0) t->cur_col  = 0;
    if (t->cur_col  >= VT100_COLS)  t->cur_col  = VT100_COLS  - 1;
}

static void cursor_home(Vt100State *t) {
    t->cur_line = t->dec_origin_mode ? t->scroll_top : 0;
    t->cur_col  = 0;
}

static void linefeed(Vt100State *t) {
    if (t->cur_line >= t->scroll_top && t->cur_line <= t->scroll_bottom) {
        if (t->cur_line == t->scroll_bottom)
            scroll_up_region(t);
        else
            t->cur_line++;
    } else if (t->cur_line < VT100_LINES - 1) {
        t->cur_line++;
    }
}

/* ── Erase helpers ───────────────────────────────────────────────────────── */

static void erase_to_eol(Vt100State *t) {
    clear_line_range(t, t->cur_line, t->cur_col, VT100_COLS - 1);
}

static void erase_to_bol(Vt100State *t) {
    clear_line_range(t, t->cur_line, 0, t->cur_col - 1);
}

static void erase_line(Vt100State *t) {
    clear_line_range(t, t->cur_line, 0, VT100_COLS - 1);
}

static void erase_to_eos(Vt100State *t) {
    erase_to_eol(t);
    clear_screen_range(t, t->cur_line + 1, t->scroll_bottom);
}

static void erase_to_bos(Vt100State *t) {
    erase_to_bol(t);
    clear_screen_range(t, t->scroll_top, t->cur_line - 1);
}

static void clear_screen(Vt100State *t) {
    clear_screen_range(t, 0, VT100_LINES - 1);
    t->cur_line = 0;
    t->cur_col  = 0;
    t->full_redraw = true;
}

/* ── Insert/Delete helpers ───────────────────────────────────────────────── */

static void delete_char(Vt100State *t) {
    int l = t->cur_line, c = t->cur_col;
    for (int i = c; i < VT100_COLS - 1; i++) {
        t->text   [l][i] = t->text   [l][i+1];
        t->fcolor [l][i] = t->fcolor [l][i+1];
        t->bcolor [l][i] = t->bcolor [l][i+1];
        t->style  [l][i] = t->style  [l][i+1];
        t->charset[l][i] = t->charset[l][i+1];
        t->dirty  [l][i] = true;
    }
    t->text   [l][VT100_COLS-1] = ' ';
    t->fcolor [l][VT100_COLS-1] = t->cur_fg;
    t->bcolor [l][VT100_COLS-1] = t->cur_bg;
    t->style  [l][VT100_COLS-1] = 0;
    t->charset[l][VT100_COLS-1] = CS_ASCII;
    t->dirty  [l][VT100_COLS-1] = true;
}

static void insert_char(Vt100State *t) {
    int l = t->cur_line, c = t->cur_col;
    for (int i = VT100_COLS - 1; i > c; i--) {
        t->text   [l][i] = t->text   [l][i-1];
        t->fcolor [l][i] = t->fcolor [l][i-1];
        t->bcolor [l][i] = t->bcolor [l][i-1];
        t->style  [l][i] = t->style  [l][i-1];
        t->charset[l][i] = t->charset[l][i-1];
        t->dirty  [l][i] = true;
    }
    t->text   [l][c] = ' ';
    t->fcolor [l][c] = t->cur_fg;
    t->bcolor [l][c] = t->cur_bg;
    t->style  [l][c] = 0;
    t->charset[l][c] = CS_ASCII;
    t->dirty  [l][c] = true;
}

static void insert_line(Vt100State *t) {
    /* Shift lines from cursor down to scroll_bottom down by 1 */
    int bot = t->scroll_bottom;
    for (int l = bot; l > t->cur_line; l--) {
        memcpy(t->text   [l], t->text   [l-1], VT100_COLS);
        memcpy(t->fcolor [l], t->fcolor [l-1], VT100_COLS * sizeof(VtColor));
        memcpy(t->bcolor [l], t->bcolor [l-1], VT100_COLS * sizeof(VtColor));
        memcpy(t->style  [l], t->style  [l-1], VT100_COLS);
        memcpy(t->charset[l], t->charset[l-1], VT100_COLS * sizeof(VtCharset));
    }
    clear_line_range(t, t->cur_line, 0, VT100_COLS - 1);
    t->full_redraw = true;
}

static void delete_line(Vt100State *t) {
    /* Scroll from cursor to scroll_bottom up by 1 */
    int bot = t->scroll_bottom;
    for (int l = t->cur_line; l < bot; l++) {
        memcpy(t->text   [l], t->text   [l+1], VT100_COLS);
        memcpy(t->fcolor [l], t->fcolor [l+1], VT100_COLS * sizeof(VtColor));
        memcpy(t->bcolor [l], t->bcolor [l+1], VT100_COLS * sizeof(VtColor));
        memcpy(t->style  [l], t->style  [l+1], VT100_COLS);
        memcpy(t->charset[l], t->charset[l+1], VT100_COLS * sizeof(VtCharset));
    }
    clear_line_range(t, bot, 0, VT100_COLS - 1);
    t->full_redraw = true;
}

/* ── Escape parser ───────────────────────────────────────────────────────── */

static void back_to_normal(Vt100State *t) {
    t->state           = STATE_NORMAL;
    t->csi_param_count = 0;
    t->dec_private     = false;
    t->designating_g0  = false;
}

/* Apply SGR parameters (m command) */
static void apply_sgr(Vt100State *t) {
    for (int i = 0; i < t->csi_param_count; i++) {
        int p = t->csi_params[i];
        switch (p) {
        case 0:
            t->cur_fg    = t->def_fg;
            t->cur_bg    = t->def_bg;
            t->cur_style = 0;
            break;
        case 1:  t->cur_style |=  VT_BOLD;      break;
        case 4:  t->cur_style |=  VT_UNDERLINE;  break;
        case 5:  t->cur_style |=  VT_BLINK;      break;
        case 7:  t->cur_style |=  VT_REVERSE;    break;
        case 9:  t->cur_style |=  VT_STRIKE;     break;
        case 22: t->cur_style &= ~VT_BOLD;       break;
        case 24: t->cur_style &= ~VT_UNDERLINE;  break;
        case 25: t->cur_style &= ~VT_BLINK;      break;
        case 27: t->cur_style &= ~VT_REVERSE;    break;
        case 29: t->cur_style &= ~VT_STRIKE;     break;
        case 30: case 31: case 32: case 33:
        case 34: case 35: case 36: case 37:
            t->cur_fg = ansi_colors[p - 30]; break;
        case 40: case 41: case 42: case 43:
        case 44: case 45: case 46: case 47:
            t->cur_bg = ansi_colors[p - 40]; break;
        case 90: case 91: case 92: case 93:
        case 94: case 95: case 96: case 97:
            t->cur_fg = ansi_colors[8 + (p - 90)]; break;
        case 100: case 101: case 102: case 103:
        case 104: case 105: case 106: case 107:
            t->cur_bg = ansi_colors[8 + (p - 100)]; break;
        default: break;
        }
    }
}

/* Dispatch DSR response into key buffer */
static void push_dsr(Vt100State *t, const char *s) {
    key_push_str(t, s);
}

/* Process CSI final byte */
static void do_csi_final(Vt100State *t, uint8_t ch) {
    /* Ensure at least one parameter slot */
    if (t->csi_param_count == 0) {
        t->csi_params[0] = 0;
        t->csi_param_count = 1;
    }
    int p1 = t->csi_params[0];
    int p2 = (t->csi_param_count >= 2) ? t->csi_params[1] : 0;

    switch (ch) {
    case 'H': case 'f': {
        /* CUP / HVP */
        int row  = (p1 < 1 ? 1 : p1) - 1;
        int col  = (p2 < 1 ? 1 : p2) - 1;
        if (t->dec_origin_mode)
            row += t->scroll_top;
        t->cur_line = row; t->cur_col = col;
        clamp_cursor(t);
        break;
    }
    case 'A': {  /* CUU */
        int n = p1 < 1 ? 1 : p1;
        t->cur_line -= n;
        if (t->cur_line < 0) t->cur_line = 0;
        break;
    }
    case 'B': {  /* CUD */
        int n = p1 < 1 ? 1 : p1;
        t->cur_line += n;
        if (t->cur_line >= VT100_LINES) t->cur_line = VT100_LINES - 1;
        break;
    }
    case 'C': {  /* CUF */
        int n = p1 < 1 ? 1 : p1;
        t->cur_col += n;
        if (t->cur_col >= VT100_COLS) t->cur_col = VT100_COLS - 1;
        break;
    }
    case 'D': {  /* CUB */
        int n = p1 < 1 ? 1 : p1;
        t->cur_col -= n;
        if (t->cur_col < 0) t->cur_col = 0;
        break;
    }
    case 'J': {  /* ED */
        switch (p1) {
        case 0: erase_to_eos(t);                          break;
        case 1: erase_to_bos(t);                          break;
        case 2: clear_screen(t); cursor_home(t);          break;
        }
        break;
    }
    case 'K': {  /* EL */
        switch (p1) {
        case 0: erase_to_eol(t); break;
        case 1: erase_to_bol(t); break;
        case 2: erase_line(t);   break;
        }
        break;
    }
    case 'm': {  /* SGR */
        apply_sgr(t);
        break;
    }
    case 'r': {  /* DECSTBM */
        if (t->csi_param_count >= 2 && p1 > 0 && p2 > 0 && p1 < p2) {
            t->scroll_top    = p1 - 1;
            t->scroll_bottom = p2 - 1;
        } else {
            t->scroll_top    = 0;
            t->scroll_bottom = VT100_LINES - 1;
        }
        if (t->scroll_top    < 0)              t->scroll_top    = 0;
        if (t->scroll_bottom >= VT100_LINES)   t->scroll_bottom = VT100_LINES - 1;
        if (t->scroll_top    > t->scroll_bottom) {
            t->scroll_top    = 0;
            t->scroll_bottom = VT100_LINES - 1;
        }
        cursor_home(t);
        break;
    }
    case 'L': {  /* IL: insert n lines */
        int n = p1 < 1 ? 1 : p1;
        for (int i = 0; i < n; i++) insert_line(t);
        break;
    }
    case 'M': {  /* DL: delete n lines */
        int n = p1 < 1 ? 1 : p1;
        for (int i = 0; i < n; i++) delete_line(t);
        break;
    }
    case 'P': {  /* DCH: delete n chars */
        int n = p1 < 1 ? 1 : p1;
        for (int i = 0; i < n; i++) delete_char(t);
        break;
    }
    case '@': {  /* ICH: insert n blank chars */
        int n = p1 < 1 ? 1 : p1;
        for (int i = 0; i < n; i++) insert_char(t);
        break;
    }
    case 'n': {  /* DSR */
        if (!t->dec_private) {
            if (p1 == 5) {
                push_dsr(t, "\x1B[0n");
            } else if (p1 == 6) {
                char buf[32];
                int report_line = t->dec_origin_mode
                    ? (t->cur_line - t->scroll_top + 1)
                    : (t->cur_line + 1);
                snprintf(buf, sizeof(buf), "\x1B[%d;%dR", report_line, t->cur_col + 1);
                push_dsr(t, buf);
            }
        }
        break;
    }
    case 's': {  /* save cursor */
        t->saved_line = t->cur_line;
        t->saved_col  = t->cur_col;
        break;
    }
    case 'u': {  /* restore cursor */
        t->cur_line = t->saved_line;
        t->cur_col  = t->saved_col;
        clamp_cursor(t);
        break;
    }
    case 'c': {  /* DA: device attributes */
        push_dsr(t, "\x1B[?1;0c");
        break;
    }
    case 'h': {  /* DEC private mode set */
        if (t->dec_private) {
            switch (p1) {
            case  6: t->dec_origin_mode  = true;  break;
            case 25: t->cursor_visible   = true;  break;
            }
        }
        break;
    }
    case 'l': {  /* DEC private mode reset */
        if (t->dec_private) {
            switch (p1) {
            case  6: t->dec_origin_mode  = false; break;
            case 25: t->cursor_visible   = false; break;
            }
        }
        break;
    }
    default:
        break;
    }
    back_to_normal(t);
}

/* ── Main character processor ────────────────────────────────────────────── */

static void vt100_write(Vt100State *t, uint8_t ch) {
    if (!t) return;

    switch (t->state) {

    case STATE_NORMAL:
        if (ch > 0x1F && ch != 0x7F) {
            /* Printable character */
            int l = t->cur_line, c = t->cur_col;
            t->text   [l][c] = (char)ch;
            t->fcolor [l][c] = t->cur_fg;
            t->bcolor [l][c] = t->cur_bg;
            t->style  [l][c] = t->cur_style;
            t->charset[l][c] = t->use_graphics ? CS_GRAPHICS : CS_ASCII;
            t->dirty  [l][c] = true;

            t->cur_col++;
            if (t->cur_col >= VT100_COLS) {
                t->cur_col = 0;
                linefeed(t);
            }
        } else {
            switch (ch) {
            case 0x01: cursor_home(t); break;
            case 0x04: /* Ctrl-D: cursor right */
                if (t->cur_col < VT100_COLS - 1) t->cur_col++;
                break;
            case 0x05: /* Ctrl-E: cursor up */
                if (t->cur_line > 0) t->cur_line--;
                break;
            case 0x08: /* BS */
                if (t->cur_col > 0) {
                    t->cur_col--;
                    t->dirty[t->cur_line][t->cur_col] = true;
                }
                break;
            case 0x09: /* HT (tab) */
                t->cur_col = 8 * ((t->cur_col / 8) + 1);
                if (t->cur_col >= VT100_COLS) t->cur_col = VT100_COLS - 1;
                break;
            case 0x0A: case 0x0B: case 0x0C: /* LF/VT/FF */
                if (ch == 0x0C) { clear_screen(t); } else { linefeed(t); }
                break;
            case 0x0D: /* CR */
                t->cur_col = 0;
                break;
            case 0x0E: /* SO: invoke G1 */
                t->invoking_g1  = true;
                t->use_graphics = (t->charset_g1 == CS_GRAPHICS);
                break;
            case 0x0F: /* SI: invoke G0 */
                t->invoking_g1  = false;
                t->use_graphics = (t->charset_g0 == CS_GRAPHICS);
                break;
            case 0x13: /* Ctrl-S: cursor left */
                if (t->cur_col > 0) t->cur_col--;
                break;
            case 0x16: /* Ctrl-V: erase to EOL */
                erase_to_eol(t);
                break;
            case 0x18: /* Ctrl-X: cursor down */
                if (t->cur_line < VT100_LINES - 1) t->cur_line++;
                break;
            case 0x1B: /* ESC */
                t->state           = STATE_ESCAPE;
                t->csi_param_count = 0;
                t->dec_private     = false;
                break;
            case 0x7F: /* DEL: treat as BS */
                if (t->cur_col > 0) {
                    t->cur_col--;
                    t->dirty[t->cur_line][t->cur_col] = true;
                }
                break;
            default: break;
            }
        }
        break;

    case STATE_ESCAPE:
        switch (ch) {
        case '[':
            t->state = STATE_CSI;
            break;
        case '(':
            t->designating_g0 = true;
            t->state = STATE_CHARSET_DESIGNATE;
            break;
        case ')':
            t->designating_g0 = false;
            t->state = STATE_CHARSET_DESIGNATE;
            break;
        case 'D': /* IND: cursor down with scroll */
            if (t->cur_line == t->scroll_bottom)
                scroll_up_region(t);
            else if (t->cur_line < VT100_LINES - 1)
                t->cur_line++;
            back_to_normal(t);
            break;
        case 'E': /* NEL: next line */
            if (t->cur_line == t->scroll_bottom)
                scroll_up_region(t);
            else if (t->cur_line < VT100_LINES - 1)
                t->cur_line++;
            t->cur_col = 0;
            back_to_normal(t);
            break;
        case 'M': /* RI: cursor up with scroll */
            if (t->cur_line == t->scroll_top)
                scroll_down_region(t);
            else if (t->cur_line > 0)
                t->cur_line--;
            back_to_normal(t);
            break;
        case 'c': /* RIS: full reset */
            /* Reset parser state and screen */
            back_to_normal(t);
            t->cur_fg    = t->def_fg;
            t->cur_bg    = t->def_bg;
            t->cur_style = 0;
            t->scroll_top    = 0;
            t->scroll_bottom = VT100_LINES - 1;
            t->dec_origin_mode = false;
            t->cursor_visible  = true;
            t->charset_g0 = CS_ASCII;
            t->charset_g1 = CS_ASCII;
            t->invoking_g1 = false;
            t->use_graphics = false;
            clear_screen(t);
            cursor_home(t);
            break;
        default:
            back_to_normal(t);
            break;
        }
        break;

    case STATE_CSI:
        if (ch >= '0' && ch <= '9') {
            t->csi_param_count = 1;
            t->csi_params[0]   = ch - '0';
            t->state = STATE_CSI_PARAM;
        } else if (ch == '?') {
            t->dec_private     = true;
            t->csi_param_count = 1;
            t->csi_params[0]   = 0;
            t->state = STATE_CSI_PARAM;
        } else {
            /* Dispatch with no params */
            switch (ch) {
            case 'H': case 'f': cursor_home(t);                   back_to_normal(t); break;
            case 'J': erase_to_eos(t);                            back_to_normal(t); break;
            case 'K': erase_to_eol(t);                            back_to_normal(t); break;
            case 'M': delete_line(t);                             back_to_normal(t); break;
            case 'c': push_dsr(t, "\x1B[?1;0c");                 back_to_normal(t); break;
            case 's': t->saved_line = t->cur_line;
                      t->saved_col  = t->cur_col;                 back_to_normal(t); break;
            case 'u': t->cur_line = t->saved_line;
                      t->cur_col  = t->saved_col;
                      clamp_cursor(t);                            back_to_normal(t); break;
            case 'm': /* SGR reset */
                t->cur_fg    = t->def_fg;
                t->cur_bg    = t->def_bg;
                t->cur_style = 0;                                 back_to_normal(t); break;
            case 'r': /* DECSTBM reset */
                t->scroll_top    = 0;
                t->scroll_bottom = VT100_LINES - 1;
                cursor_home(t);                                   back_to_normal(t); break;
            default:                                              back_to_normal(t); break;
            }
        }
        break;

    case STATE_CSI_PARAM:
        if (ch >= '0' && ch <= '9') {
            t->csi_params[t->csi_param_count - 1] =
                t->csi_params[t->csi_param_count - 1] * 10 + (ch - '0');
            if (t->csi_params[t->csi_param_count - 1] > 9999)
                back_to_normal(t);
            /* else stay in STATE_CSI_PARAM */
        } else if (ch == ';') {
            t->csi_param_count++;
            if (t->csi_param_count > 16) { back_to_normal(t); break; }
            t->csi_params[t->csi_param_count - 1] = 0;
            /* stay in STATE_CSI_PARAM */
        } else {
            /* Final byte */
            do_csi_final(t, ch);
        }
        break;

    case STATE_CHARSET_DESIGNATE:
        switch (ch) {
        case 'B': if (t->designating_g0) t->charset_g0 = CS_ASCII;    else t->charset_g1 = CS_ASCII;    break;
        case '0': if (t->designating_g0) t->charset_g0 = CS_GRAPHICS; else t->charset_g1 = CS_GRAPHICS; break;
        case 'A': if (t->designating_g0) t->charset_g0 = CS_UK;       else t->charset_g1 = CS_UK;       break;
        default:  break;
        }
        t->use_graphics = (t->invoking_g1 ? (t->charset_g1 == CS_GRAPHICS)
                                           : (t->charset_g0 == CS_GRAPHICS));
        back_to_normal(t);
        break;
    }
}
/* ── Rendering ───────────────────────────────────────────────────────────── */

#ifndef GEMU_DOS
/* What a cell shows: its colours (reverse applied), and the character to
 * draw - 0 for none (a space, or blinked off); *graphics if it's one of the
 * special graphics set's ('_'..'~'). */
static char cell_look(const Vt100State *t, int line, int col,
                      VtColor *fg, VtColor *bg, bool *graphics) {
    uint8_t st = t->style[line][col];
    *fg = t->fcolor[line][col];
    *bg = t->bcolor[line][col];
    if (st & VT_REVERSE) { VtColor tmp = *fg; *fg = *bg; *bg = tmp; }
    char ch = t->text[line][col];
    *graphics = false;
    if (ch == ' ' || ch == '\0' || ((st & VT_BLINK) && !t->cursor_on)) return 0;
    *graphics = t->charset[line][col] == CS_GRAPHICS && ch >= '_' && ch <= '~';
    return ch;
}
#endif

#ifdef GEMU_DOS
/* ── The text screen (DOS) ───────────────────────────────────────────────── */

/* The text mode's colour nearest c */
static uint8_t text_colour(VtColor c) {
    static const uint8_t cga[16][3] = {
        {0,0,0}, {0,0,170}, {0,170,0}, {0,170,170}, {170,0,0}, {170,0,170}, {170,85,0}, {170,170,170},
        {85,85,85}, {85,85,255}, {85,255,85}, {85,255,255}, {255,85,85}, {255,85,255}, {255,255,85}, {255,255,255},
    };
    int best = 0;
    long best_d = 0x7FFFFFFFL;
    for (int i = 0; i < 16; i++) {
        long dr = (long)c.r - cga[i][0], dg = (long)c.g - cga[i][1], db = (long)c.b - cga[i][2];
        long d = dr * dr + dg * dg + db * db;
        if (d < best_d) { best_d = d; best = i; }
    }
    return (uint8_t)best;
}

/* The special graphics set ('_'..'~') in CP437 */
static const uint8_t graphics_cp437[32] = {
    ' ', 0x04, 0xB1, 0xF9, 0xF9, 0xF9, 0xF9, 0xF8, 0xF1, 0xF9, 0xF9, 0xD9, 0xBF, 0xDA, 0xC0, 0xC5,
    0xC4, 0xC4, 0xC4, 0xC4, '_', 0xC3, 0xB4, 0xC1, 0xC2, 0xB3, 0xF3, 0xF2, 0xE3, '!', 0x9C, 0xFA,
};

static void vt100_render(Vt100State *t) {
    if (dos_view_shown() != &t->view) return;
    uint16_t DOSFAR *cells = dos_text_cells();
    for (int l = 0; l < VT100_LINES; l++)
        for (int c = 0; c < VT100_COLS; c++) {
            if (!t->full_redraw && !t->dirty[l][c]) continue;
            t->dirty[l][c] = false;
            uint8_t st = t->style[l][c];
            VtColor fg = t->fcolor[l][c], bg = t->bcolor[l][c];
            if (st & VT_REVERSE) { VtColor tmp = fg; fg = bg; bg = tmp; }
            uint8_t f = text_colour(fg), b = text_colour(bg) & 7;
            if (st & VT_BOLD) f |= 8;
            uint8_t ch = (uint8_t)t->text[l][c];
            if (!ch) ch = ' ';
            if (t->charset[l][c] == CS_GRAPHICS && ch >= '_' && ch <= '~') ch = graphics_cp437[ch - '_'];
            else if (t->charset[l][c] == CS_UK && ch == '#') ch = 0x9C;
            cells[l * DOS_COLS + c] = (uint16_t)((b << 4 | f) << 8 | ch);
        }
    if (t->full_redraw) {
        for (int c = 0; c < DOS_COLS; c++) cells[VT100_LINES * DOS_COLS + c] = 0x7020;
        for (int c = 0; t->title[c] && c < DOS_COLS - 1; c++)
            cells[VT100_LINES * DOS_COLS + 1 + c] = (uint16_t)(0x7000 | (uint8_t)t->title[c]);
    }
    t->full_redraw = false;
    if (t->cursor_visible) dos_text_cursor(t->cur_col < DOS_COLS ? t->cur_col : DOS_COLS - 1, t->cur_line);
    else dos_text_cursor(-1, -1);
}

/* The keys SDL's window maps in GEMU's process_keydown(); the printable
 * ones are the characters they type. */
static void text_keydown(Vt100State *t, unsigned vk) {
    bool ctrl = dos_key_held(VK_CONTROL) && !dos_key_held(VK_MENU);
    switch (vk) {
    case VK_UP:     key_push(t, 0x05); return;   /* Ctrl-E */
    case VK_DOWN:   key_push(t, 0x18); return;   /* Ctrl-X */
    case VK_RIGHT:  key_push(t, 0x04); return;   /* Ctrl-D */
    case VK_LEFT:   key_push(t, 0x13); return;   /* Ctrl-S */
    case VK_DELETE: key_push(t, 0x7F); return;
    case VK_F1:     key_push_str(t, "\x1BOP"); return;
    case VK_F2:     key_push_str(t, "\x1BOQ"); return;
    case VK_F3:     key_push_str(t, "\x1BOR"); return;
    case VK_F4:     key_push_str(t, "\x1BOS"); return;
    case VK_HOME:   key_push(t, 0x01); return;   /* Ctrl-A */
    case VK_END:    key_push_str(t, "\x1B[F"); return;
    case VK_PRIOR:  key_push_str(t, "\x1B[5~"); return;
    case VK_NEXT:   key_push_str(t, "\x1B[6~"); return;
    case VK_INSERT: key_push_str(t, "\x1B[2~"); return;
    case VK_ESCAPE: key_push(t, 0x1B); return;
    case VK_BACK:   key_push(t, 0x08); return;
    case VK_TAB:    key_push(t, 0x09); return;
    case VK_RETURN: key_push(t, 0x0D); return;   /* and the keypad's Enter */
    default: break;
    }
    if (!ctrl) return;
    if (vk >= 'A' && vk <= 'Z') { key_push(t, (uint8_t)(vk - 'A' + 1)); return; }
    switch (vk) {
    case 0xDB: key_push(t, 0x1B); return;   /* [ */
    case 0xDC: key_push(t, 0x1C); return;   /* \ */
    case 0xDD: key_push(t, 0x1D); return;   /* ] */
    case '6':  key_push(t, 0x1E); return;
    case 0xBD: key_push(t, 0x1F); return;   /* - */
    default: break;
    }
}

static void view_show(DosView *v, int which) {
    Vt100State *t = v->ud;
    (void)which;
    if (dos_mode() != 3) dos_set_mode(3);
    t->full_redraw = true;
    vt100_render(t);
}

static void view_key(DosView *v, const DosKeyEvent *ev) {
    Vt100State *t = v->ud;
    if (!ev->down) return;
    text_keydown(t, ev->vk);
    if (ev->ch >= 0x20 && ev->ch < 0x7F && !dos_key_held(VK_CONTROL)) key_push(t, ev->ch);
}

static bool gdi_create(Vt100State *t, const char *title) {
    snprintf(t->title, sizeof t->title, "%s", title);
    t->view.order = DOS_VIEW_TERMINAL;
    t->view.n = 1;
    t->view.show = view_show;
    t->view.key = view_key;
    t->view.ud = t;
    dos_init();
    dos_view_add(&t->view);
    if (!dos_view_shown()) dos_view_show(&t->view, 0);
    return true;
}

static void gdi_destroy(Vt100State *t) {
    dos_view_remove(&t->view);
}

#else
/* ── Drawing ─────────────────────────────────────────────────────────────── */

static COLORREF colour(VtColor c) { return RGB(c.r, c.g, c.b); }

/* a rectangle in c: ExtTextOut's opaque box, GDI's quickest fill */
static void fill(Vt100State *t, int x, int y, int w, int h, VtColor c) {
    RECT r;
    SetRect(&r, x, y, x + w, y + h);
    SetBkColor(t->memdc, colour(c));
    ExtTextOut(t->memdc, x, y, ETO_OPAQUE, &r, "", 0, NULL);
}

static void text_at(Vt100State *t, int x, int y, const char *s, int n, VtColor fg, bool bold) {
    SetTextColor(t->memdc, colour(fg));
    TextOut(t->memdc, x, y, s, n);
    if (bold) TextOut(t->memdc, x + 1, y, s, n);
}

/* The special graphics character ch ('_'..'~') in cell (x, y), in fg. */
static void draw_graphic(Vt100State *t, int x, int y, char ch, VtColor fg, bool bold) {
    /* box pieces: which arms reach out from the cell's middle */
    enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8 };
    static const char box_ch[] = "jklmnqtuvwx";
    static const uint8_t box_arms[] = {
        UP | LEFT, DOWN | LEFT, DOWN | RIGHT, UP | RIGHT, UP | DOWN | LEFT | RIGHT,
        LEFT | RIGHT, UP | DOWN | RIGHT, UP | DOWN | LEFT, UP | LEFT | RIGHT,
        DOWN | LEFT | RIGHT, UP | DOWN,
    };
    int lw = bold ? 2 : 1;
    int cx = x + CELL_W / 2 - lw / 2, cy = y + CELL_H / 2 - lw / 2;
    const char *p = strchr(box_ch, ch);
    if (p && ch) {
        uint8_t arms = box_arms[p - box_ch];
        if (arms & LEFT)  fill(t, x, cy, cx - x + lw, lw, fg);
        if (arms & RIGHT) fill(t, cx, cy, x + CELL_W - cx, lw, fg);
        if (arms & UP)    fill(t, cx, y, lw, cy - y + lw, fg);
        if (arms & DOWN)  fill(t, cx, cy, lw, y + CELL_H - cy, fg);
        return;
    }
    switch (ch) {
    case 'o': fill(t, x, y + 2,  CELL_W, lw, fg); return;   /* scan line 1 */
    case 'p': fill(t, x, y + 7,  CELL_W, lw, fg); return;   /* 3 */
    case 'r': fill(t, x, y + 16, CELL_W, lw, fg); return;   /* 7 */
    case 's': fill(t, x, y + 21, CELL_W, lw, fg); return;   /* 9 */
    case '`': {                                             /* diamond */
        POINT pt[4];
        HBRUSH br = CreateSolidBrush(colour(fg));
        HPEN pen = CreatePen(PS_SOLID, 1, colour(fg));
        HGDIOBJ ob = SelectObject(t->memdc, br), op = SelectObject(t->memdc, pen);
        pt[0].x = x + CELL_W / 2;  pt[0].y = y + CELL_H / 2 - 5;
        pt[1].x = x + CELL_W / 2 + 5; pt[1].y = y + CELL_H / 2;
        pt[2].x = x + CELL_W / 2;  pt[2].y = y + CELL_H / 2 + 5;
        pt[3].x = x + CELL_W / 2 - 5; pt[3].y = y + CELL_H / 2;
        Polygon(t->memdc, pt, 4);
        SelectObject(t->memdc, ob);
        SelectObject(t->memdc, op);
        DeleteObject(br);
        DeleteObject(pen);
        return;
    }
    case 'a': {                                             /* checkerboard */
        COLORREF c = colour(fg);
        for (int j = 0; j < CELL_H; j++)
            for (int i = j & 1; i < CELL_W; i += 2)
                SetPixel(t->memdc, x + i, y + j, c);
        return;
    }
    case 'b': case 'c': case 'd': case 'e': case 'h': case 'i': {
        /* control pictures: HT FF CR LF NL VT, two small letters */
        static const char pics[] = "bHTcFFdCReLFhNLiVT";
        const char *q = strchr(pics, ch);
        HGDIOBJ of = SelectObject(t->memdc, t->hsmall);
        SetTextColor(t->memdc, colour(fg));
        TextOut(t->memdc, x, y + 3, q + 1, 1);
        TextOut(t->memdc, x + CELL_W / 2, y + CELL_H / 2, q + 2, 1);
        SelectObject(t->memdc, of);
        return;
    }
    case 'y': case 'z': case '{': case '|': {               /* <= >= pi != */
        static const char sym[] = "y\xA3z\xB3{p|\xB9";
        const char *q = strchr(sym, ch);
        HGDIOBJ of = SelectObject(t->memdc, t->hsymbol);
        text_at(t, x, y + (CELL_H - t->font_h) / 2, q + 1, 1, fg, bold);
        SelectObject(t->memdc, of);
        return;
    }
    case 'f': case 'g': case '}': case '~': {               /* degree, +-, pound, middle dot */
        static const char ansi[] = "f\xB0g\xB1}\xA3~\xB7";
        const char *q = strchr(ansi, ch);
        text_at(t, x, y + (CELL_H - t->font_h) / 2, q + 1, 1, fg, bold);
        return;
    }
    default:                                                /* '_': a blank */
        return;
    }
}

static void render_cell(Vt100State *t, int line, int col) {
    int x = BORDER + col  * CELL_W;
    int y = BORDER + line * CELL_H;
    uint8_t st = t->style[line][col];
    VtColor fg, bg;
    bool graphics;
    char ch = cell_look(t, line, col, &fg, &bg, &graphics);

    fill(t, x, y, CELL_W, CELL_H, bg);
    if (!ch) return;
    if (graphics) {
        draw_graphic(t, x, y, ch, fg, (st & VT_BOLD) != 0);
        return;
    }
    text_at(t, x, y + (CELL_H - t->font_h) / 2, &ch, 1, fg, (st & VT_BOLD) != 0);
    if (st & VT_UNDERLINE) fill(t, x, y + t->font_ascent + 2, CELL_W, 1, fg);
    if (st & VT_STRIKE)    fill(t, x, y + CELL_H / 2, CELL_W, 1, fg);
}

static void render_cursor(Vt100State *t) {
    if (!t->cursor_visible || !t->cursor_on) return;
    int l = t->cur_line, c = t->cur_col;
    if (l < 0 || l >= VT100_LINES || c < 0 || c >= VT100_COLS) return;
    /* a bar under the cell, in its foreground colour */
    fill(t, BORDER + c * CELL_W, BORDER + l * CELL_H + CELL_H - 3, CELL_W, 3, t->fcolor[l][c]);
}

static void vt100_render(Vt100State *t) {
    bool needs_update = t->full_redraw;

    if (!needs_update) {
        for (int l = 0; l < VT100_LINES && !needs_update; l++)
            for (int c = 0; c < VT100_COLS; c++)
                if (t->dirty[l][c]) { needs_update = true; break; }
    }

    if (!needs_update) return;

    if (t->full_redraw)
        fill(t, 0, 0, WIN_W, WIN_H, t->def_bg);

    for (int l = 0; l < VT100_LINES; l++) {
        for (int c = 0; c < VT100_COLS; c++) {
            if (t->full_redraw || t->dirty[l][c]) {
                render_cell(t, l, c);
                t->dirty[l][c] = false;
            }
        }
    }

    render_cursor(t);
    InvalidateRect(t->hwnd, NULL, FALSE);      /* WM_PAINT copies memdc, now */
    UpdateWindow(t->hwnd);
    t->full_redraw = false;
}

/* ── The window ──────────────────────────────────────────────────────────── */

#define VT_CLASS "GemuVt100"

/* The keys SDL's window maps in GEMU's process_keydown(); the printable
 * ones come as WM_CHAR. */
static void gdi_keydown(Vt100State *t, WPARAM vk) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0;
    switch (vk) {
    case VK_UP:     key_push(t, 0x05); return;   /* Ctrl-E */
    case VK_DOWN:   key_push(t, 0x18); return;   /* Ctrl-X */
    case VK_RIGHT:  key_push(t, 0x04); return;   /* Ctrl-D */
    case VK_LEFT:   key_push(t, 0x13); return;   /* Ctrl-S */
    case VK_DELETE: key_push(t, 0x7F); return;
    case VK_F1:     key_push_str(t, "\x1BOP"); return;
    case VK_F2:     key_push_str(t, "\x1BOQ"); return;
    case VK_F3:     key_push_str(t, "\x1BOR"); return;
    case VK_F4:     key_push_str(t, "\x1BOS"); return;
    case VK_HOME:   key_push(t, 0x01); return;   /* Ctrl-A */
    case VK_END:    key_push_str(t, "\x1B[F"); return;
    case VK_PRIOR:  key_push_str(t, "\x1B[5~"); return;
    case VK_NEXT:   key_push_str(t, "\x1B[6~"); return;
    case VK_INSERT: key_push_str(t, "\x1B[2~"); return;
    case VK_ESCAPE: key_push(t, 0x1B); return;
    case VK_BACK:   key_push(t, 0x08); return;
    case VK_TAB:    key_push(t, 0x09); return;
    case VK_RETURN: key_push(t, 0x0D); return;   /* and the keypad's Enter */
    default: break;
    }
    if (!ctrl) return;
    if (vk >= 'A' && vk <= 'Z') { key_push(t, (uint8_t)(vk - 'A' + 1)); return; }
    switch (vk) {
    case 0xDB: key_push(t, 0x1B); return;   /* [ */
    case 0xDC: key_push(t, 0x1C); return;   /* \ */
    case 0xDD: key_push(t, 0x1D); return;   /* ] */
    case '6':  key_push(t, 0x1E); return;
    case 0xBD: key_push(t, 0x1F); return;   /* - */
    default: break;
    }
}

LRESULT CALLBACK __export gemu_vt100_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Vt100State *t = (Vt100State *)GetWindowLong(hwnd, 0);
    if (!t) return DefWindowProc(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_KEYDOWN:
        gdi_keydown(t, wp);
        return 0;
    case WM_CHAR:
        if (wp >= 0x20 && wp < 0x7F) key_push(t, (uint8_t)wp);
        return 0;
    case WM_CLOSE:
        t->should_quit = true;
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        BitBlt(dc, 0, 0, WIN_W, WIN_H, t->memdc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        if (IsIconic(hwnd)) break;
        return 1;                               /* WM_PAINT covers it all */
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

static bool gdi_create(Vt100State *t, const char *title) {
    static bool registered;
    if (!registered) {
        WNDCLASS wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc   = gemu_vt100_wndproc;
        wc.cbWndExtra    = sizeof(Vt100State *);
        wc.hInstance     = gemu_win16_instance;
        wc.hIcon         = LoadIcon(gemu_win16_instance, MAKEINTRESOURCE(1));
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = VT_CLASS;
        /* (another copy of GEMU may have it: classes are the program's) */
        registered = RegisterClass(&wc) != 0 || gemu_win16_previous;
        if (!registered) {
            gemu_err("vt100: RegisterClass failed\n");
            return false;
        }
    }

    t->hfont = CreateFont(-FONT_SIZE_PT, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET,
                          OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                          FIXED_PITCH | FF_MODERN, "Courier New");
    t->hsymbol = CreateFont(-FONT_SIZE_PT, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, SYMBOL_CHARSET,
                            OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE, "Symbol");
    t->hsmall = CreateFont(-9, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                           VARIABLE_PITCH | FF_SWISS, "Arial");

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r;
    SetRect(&r, 0, 0, WIN_W, WIN_H);
    AdjustWindowRect(&r, style, FALSE);
    t->hwnd = CreateWindow(VT_CLASS, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top, NULL, NULL,
                           gemu_win16_instance, NULL);
    if (!t->hwnd) {
        gemu_err("vt100: CreateWindow failed\n");
        return false;
    }

    HDC dc = GetDC(t->hwnd);
    t->memdc = CreateCompatibleDC(dc);
    t->bmp = CreateCompatibleBitmap(dc, WIN_W, WIN_H);
    ReleaseDC(t->hwnd, dc);
    if (!t->memdc || !t->bmp) {
        gemu_err("vt100: no memory for the terminal's picture\n");
        return false;
    }
    t->old_bmp = SelectObject(t->memdc, t->bmp);
    if (t->hfont) t->old_font = SelectObject(t->memdc, t->hfont);
    SetBkMode(t->memdc, TRANSPARENT);
    TEXTMETRIC tm;
    GetTextMetrics(t->memdc, &tm);
    t->font_ascent = tm.tmAscent;
    t->font_h = tm.tmHeight;

    SetWindowLong(t->hwnd, 0, (LONG)t);
    ShowWindow(t->hwnd, SW_SHOWNOACTIVATE);
    return true;
}

static void gdi_destroy(Vt100State *t) {
    if (t->hwnd) {
        SetWindowLong(t->hwnd, 0, 0L);
        DestroyWindow(t->hwnd);
    }
    if (t->memdc) {
        if (t->old_font) SelectObject(t->memdc, t->old_font);
        if (t->old_bmp) SelectObject(t->memdc, t->old_bmp);
        DeleteDC(t->memdc);
    }
    if (t->bmp) DeleteObject(t->bmp);
    if (t->hfont) DeleteObject(t->hfont);
    if (t->hsymbol) DeleteObject(t->hsymbol);
    if (t->hsmall) DeleteObject(t->hsmall);
}

#endif

/* ── Public API ──────────────────────────────────────────────────────────── */

static void vt100_poll(Vt100State *t) {
    if (!t) return;

#ifdef GEMU_DOS
    dos_pump();                   /* (the keys; the cursor blinks itself) */
#else
    /* its messages, when nothing else has taken them yet (the display's
     * poll dispatches them to the window too) */
    MSG m;
    while (PeekMessage(&m, t->hwnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessage(&m);
    }
#endif

#ifndef GEMU_DOS
    /* Cursor blink */
    uint32_t now = gemu_host_ms();
    if ((now - t->last_blink_ms) >= BLINK_MS) {
        t->last_blink_ms = now;
        t->cursor_on     = !t->cursor_on;
        t->full_redraw   = true;
    }
#endif

    vt100_render(t);
}

static bool vt100_key_available(Vt100State *t) {
    if (!t) return false;
    return t->key_head != t->key_tail;
}

static uint8_t vt100_read_key(Vt100State *t) {
    if (!t || t->key_head == t->key_tail) return 0;
    uint8_t ch = t->key_buf[t->key_tail];
    t->key_tail = (t->key_tail + 1) & (KEY_BUF_SIZE - 1);
    return ch;
}

static bool vt100_should_quit(Vt100State *t) {
    return t ? t->should_quit : true;
}

void vt100_destroy(Vt100State *t) {
    if (!t) return;
    gdi_destroy(t);
    free(t);
}

Vt100State *vt100_create(GemuDisplayType dtype, const char *role) {
    char title[200];
    gemu_window_title(title, sizeof(title), role, false);
    (void)dtype;

    Vt100State *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    if (!gdi_create(t, title)) { vt100_destroy(t); return NULL; }
#ifdef GEMU_DOS
    t->view.name = role ? role : "Terminal";      /* (in the View menu) */
#endif

    /* Initialise state */
    t->def_fg   = default_fg;
    t->def_bg   = default_bg;
    t->cur_fg   = t->def_fg;
    t->cur_bg   = t->def_bg;
    t->cur_style     = 0;
    t->cursor_visible = true;
    t->cursor_on      = true;
    t->scroll_top     = 0;
    t->scroll_bottom  = VT100_LINES - 1;
    t->charset_g0     = CS_ASCII;
    t->charset_g1     = CS_ASCII;
    t->state          = STATE_NORMAL;
    t->last_blink_ms  = gemu_host_ms();
    t->full_redraw    = true;

    /* Fill screen with spaces */
    for (int l = 0; l < VT100_LINES; l++) {
        for (int c = 0; c < VT100_COLS; c++) {
            t->text   [l][c] = ' ';
            t->fcolor [l][c] = t->def_fg;
            t->bcolor [l][c] = t->def_bg;
            t->style  [l][c] = 0;
            t->charset[l][c] = CS_ASCII;
        }
    }

    /* Initial render */
    vt100_render(t);

#ifdef GEMU_DOS
    gemu_log("vt100: terminal created (Ctrl+Alt+3)\n");
#else
    gemu_log("vt100: terminal window created (%dx%d)\n", WIN_W, WIN_H);
#endif
    return t;
}

/* ── GemuSerial adapter ──────────────────────────────────────────────────── */

static void     ser_write(void *ud, uint8_t ch) { vt100_write(ud, ch); }
static uint8_t  ser_read (void *ud)             { return vt100_read_key(ud); }
static bool     ser_avail(void *ud)             { return vt100_key_available(ud); }
static void     ser_poll (void *ud)             { vt100_poll(ud); }
static bool     ser_quit (void *ud)             { return vt100_should_quit(ud); }
static uint32_t ser_fwd  (void *ud)             { (void)ud; return 0; }

void vt100_as_serial(Vt100State *t, GemuSerial *out) {
    memset(out, 0, sizeof *out);
    out->ud            = t;
    out->write_byte    = ser_write;
    out->read_byte     = ser_read;
    out->key_available = ser_avail;
    out->poll          = ser_poll;
    out->should_quit   = ser_quit;
    out->pop_forwarded = ser_fwd;
}
