/*
 * (GEMU16) GEMU.INI for the DOS programs, and Windows 2's (which has only
 * WIN.INI's functions): beside the program (the core, GCMOS.EXE ...), as
 * Windows 3's GetPrivateProfileString() and
 * WritePrivateProfileString() have it in the Windows directory - the same
 * file, [section] and key=value lines, names in either case.
 */
#include "gemu_display_priv.h"
#include "gemu/util.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INI_MAX 16000u

static char *slurp(const char *path, size_t *len) {
    char *buf = malloc(INI_MAX + 1);
    if (!buf) return NULL;
    FILE *f = fopen(path, "rb");
    *len = f ? fread(buf, 1, INI_MAX, f) : 0;
    if (f) fclose(f);
    buf[*len] = 0;
    return buf;
}

static void trim(const char **s, const char **e) {
    while (*s < *e && isspace((unsigned char)**s)) (*s)++;
    while (*e > *s && isspace((unsigned char)(*e)[-1])) (*e)--;
}

static bool same(const char *s, const char *e, const char *name) {
    size_t n = strlen(name);
    return (size_t)(e - s) == n && strnicmp(s, name, n) == 0;
}

/* Where in buf (len) section's key line is, and its end: line start, value
 * start and end, and where the section ends (to add the key there) */
typedef struct { const char *line, *val, *val_end, *line_end, *sect_end; bool have_sect; } Found;

static bool find(const char *buf, size_t len, const char *section, const char *key, Found *f) {
    const char *p = buf, *end = buf + len;
    bool in = false;
    memset(f, 0, sizeof *f);
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        const char *next = eol ? eol + 1 : end;
        const char *s = p, *e = eol ? eol : end;
        trim(&s, &e);
        if (s < e && *s == '[') {
            const char *cs = s + 1, *ce = memchr(cs, ']', (size_t)(e - cs));
            if (in) { f->sect_end = p; return false; }
            if (ce) { trim(&cs, &ce); in = same(cs, ce, section); }
            if (in) f->have_sect = true;
        } else if (in && s < e) {
            const char *eq = memchr(s, '=', (size_t)(e - s));
            if (eq) {
                const char *ks = s, *ke = eq;
                trim(&ks, &ke);
                if (same(ks, ke, key)) {
                    const char *vs = eq + 1, *ve = e;
                    trim(&vs, &ve);
                    f->line = p; f->val = vs; f->val_end = ve; f->line_end = next;
                    return true;
                }
            }
        }
        p = next;
    }
    if (in) f->sect_end = end;
    return false;
}

bool gemu_ini_read(const char *section, const char *key, char *buf, int bufsz) {
    char path[160];
    size_t len;
    gemu_config_path(path, sizeof path, "GEMU.INI");
    char *ini = slurp(path, &len);
    Found f;
    bool ok = ini && find(ini, len, section, key, &f);
    if (ok) {
        size_t n = (size_t)(f.val_end - f.val);
        if (n >= (size_t)bufsz) n = (size_t)bufsz - 1;
        memcpy(buf, f.val, n);
        buf[n] = 0;
    } else if (bufsz > 0) {
        buf[0] = 0;
    }
    free(ini);
    return ok;
}

bool gemu_ini_write(const char *section, const char *key, const char *value) {
    char path[160];
    size_t len;
    gemu_config_path(path, sizeof path, "GEMU.INI");
    char *ini = slurp(path, &len);
    if (!ini) return false;
    Found f;
    const char *cut_from, *cut_to;
    char add[200];
    if (find(ini, len, section, key, &f)) {
        cut_from = f.line; cut_to = f.line_end;
        snprintf(add, sizeof add, "%s=%s\r\n", key, value);
    } else if (f.have_sect) {
        cut_from = cut_to = f.sect_end;
        snprintf(add, sizeof add, "%s%s=%s\r\n",
                 f.sect_end > ini && f.sect_end[-1] != '\n' ? "\r\n" : "", key, value);
    } else {
        cut_from = cut_to = ini + len;
        snprintf(add, sizeof add, "%s[%s]\r\n%s=%s\r\n",
                 len && ini[len - 1] != '\n' ? "\r\n" : "", section, key, value);
    }
    FILE *out = fopen(path, "wb");
    bool ok = out != NULL;
    if (out) {
        ok = fwrite(ini, 1, (size_t)(cut_from - ini), out) == (size_t)(cut_from - ini) &&
             fputs(add, out) >= 0 &&
             fwrite(cut_to, 1, (size_t)(ini + len - cut_to), out) == (size_t)(ini + len - cut_to);
        ok = fclose(out) == 0 && ok;
    }
    free(ini);
    return ok;
}
