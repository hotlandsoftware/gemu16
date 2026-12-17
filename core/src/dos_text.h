#pragma once
/*
 * dos_text.c - text screens for the DOS programs: what Windows' message
 * boxes, dialogs and edit controls are in GEMU16's Windows programs.  A
 * modal screen (a message, a question, a list) takes the screen in 80x25
 * text and gives it back (dos_view_redraw) when it's done.
 */
#include "gemu/dos.h"
#include <stdbool.h>
#include <stddef.h>

#define DOS_ATTR_SCREEN 0x07     /* grey on black */
#define DOS_ATTR_BOX    0x1F     /* white on blue */
#define DOS_ATTR_SEL    0x70     /* black on grey: the selection */
#define DOS_ATTR_TITLE  0x1E     /* yellow on blue */

void dos_text_clear(uint8_t attr);
/* s at x, y (clipped at the screen's edge, and at max characters if >= 0) */
void dos_text_put(int x, int y, const char *s, int max, uint8_t attr);
void dos_text_fill(int x, int y, int w, int h, char c, uint8_t attr);
/* A framed box, title centred in its top edge (NULL: none) */
void dos_text_box(int x, int y, int w, int h, const char *title, uint8_t attr);

/* The next key pressed (idling meanwhile) */
void dos_text_key(DosKeyEvent *ev);

/* A modal screen begins (the screen in text mode) and ends (the view back) */
void dos_text_begin(void);
void dos_text_end(void);

void dos_message(const char *title, const char *text);
bool dos_yes_no(const char *title, const char *text);
/* A line typed into buf (it starts with buf's text); false: Esc */
bool dos_input_line(const char *title, const char *prompt, char *buf, size_t len);
/* One of items, sel at first; -1: Esc */
int  dos_choose(const char *title, const char *prompt, const char *const *items, int n, int sel);
/* A file, from a list of the directory's (and its drives' and parents'), or
 * a name typed; false: Esc */
bool dos_choose_file(const char *title, char *path, size_t len);
/* The same, asking with these (the menus' dialogs: dos_menu.c) */
typedef struct {
    int  (*choose)(const char *title, const char *prompt, const char *const *items, int n, int sel);
    bool (*input_line)(const char *title, const char *prompt, char *buf, size_t len);
} DosChooserUi;
bool dos_choose_file_with(const DosChooserUi *ui, const char *title, char *path, size_t len);
