#pragma once
/*
 * A file, from a list of a directory's (its folders and ".." included)
 * or a name typed: what the DOS programs have for an Open
 * dialog, and the Windows programs where there's no COMMDLG.DLL.  The list
 * and the line to type in are the caller's (file_chooser.c).
 */
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    /* One of items, sel at first; -1: cancelled */
    int  (*choose)(const char *title, const char *prompt, const char *const *items, int n, int sel);
    /* A line typed into buf (it starts with buf's text); false: cancelled */
    bool (*input_line)(const char *title, const char *prompt, char *buf, size_t len);
} GemuChooserUi;

/* Starts in the current directory; false: cancelled */
bool gemu_choose_file_with(const GemuChooserUi *ui, const char *title, char *path, size_t len);

/* The same, listing only files that match one of patterns ("*.ch8;*.8o",
   as an Open dialog's filter has them; NULL: every file).  Folders are
   always listed. */
bool gemu_choose_file_matching(const GemuChooserUi *ui, const char *title, const char *patterns,
                               char *path, size_t len);
