/*
 * Choosing a file with a list (gemu/file_chooser.h): the DOS programs' text
 * and menu screens, and the Windows programs where Windows has no Open
 * dialog (Windows 3.0 without COMMDLG.DLL: win16_dll.c).  DOS's own calls
 * list the directory, which Windows programs can make too.
 */
#include "file_chooser.h"
#include <direct.h>
#include <ctype.h>
#include <dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 400
#define TYPE_ONE  "[ Type a file name ]"

static int by_name(const void *a, const void *b) {
    const char *x = *(const char *const *)a, *y = *(const char *const *)b;
    bool dx = x[strlen(x) - 1] == '\\', dy = y[strlen(y) - 1] == '\\';
    if (dx != dy) return dx ? -1 : 1;           /* directories first */
    return strcmp(x, y);
}

/* A DOS wildcard (* and ?), case ignored */
static bool wild(const char *p, const char *s) {
    for (; *p; p++, s++) {
        if (*p == '*') {
            for (;; s++) {
                if (wild(p + 1, s)) return true;
                if (!*s) return false;
            }
        }
        if (!*s) return false;
        if (*p != '?' && toupper((unsigned char)*p) != toupper((unsigned char)*s)) return false;
    }
    return !*s;
}

/* One of the ;-separated patterns; "*.*" also takes a name with no dot */
static bool matches(const char *patterns, const char *name) {
    if (!patterns || !*patterns) return true;
    while (*patterns) {
        char one[32];
        size_t k = strcspn(patterns, ";");
        if (k < sizeof one) {
            memcpy(one, patterns, k);
            one[k] = 0;
            if (strcmp(one, "*.*") == 0 || strcmp(one, "*") == 0 || wild(one, name)) return true;
        }
        patterns += k;
        while (*patterns == ';' || *patterns == ' ') patterns++;
    }
    return false;
}

bool gemu_choose_file_with(const GemuChooserUi *ui, const char *title, char *path, size_t len) {
    return gemu_choose_file_matching(ui, title, NULL, path, len);
}

bool gemu_choose_file_matching(const GemuChooserUi *ui, const char *title, const char *patterns,
                               char *path, size_t len) {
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
            if (strcmp(f.name, ".") != 0 &&
                ((f.attrib & _A_SUBDIR) || matches(patterns, f.name))) {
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
