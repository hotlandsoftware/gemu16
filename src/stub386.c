/*
 * stub386.c - the DOS front of the 32-bit core (GCMOS.EXE in DOS): its
 * MZ program, which DOS runs, in front of the 32-bit program (LE), which
 * DOS/32A runs.  An 8086 program, so that any PC can run it and be told:
 * on less than a 386 it says so, and ends; on a 386 or later it runs
 * DOS32A.EXE (beside the core, or on PATH) with the core and its command
 * line - Watcom's WSTUB.EXE, which does the same for DOS/4GW, but for the
 * CPU check.
 */
#include <io.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FLAGS as they read back after flags were put in them (the old put back):
 * an 8086 or 80186 always has bits 12-15 set, a 286 in real mode always
 * clear; a 386 keeps what was put. */
unsigned flags_after(unsigned flags);
#pragma aux flags_after = \
    "pushf"               \
    "push ax"             \
    "popf"                \
    "pushf"               \
    "pop ax"              \
    "popf"                \
    parm [ax] value [ax];

static int is_386(void) {
    if ((flags_after(0x0000u) & 0xF000u) == 0xF000u) return 0;   /* 8086, 80186 */
    if ((flags_after(0x7000u) & 0x7000u) == 0) return 0;         /* 286 */
    return 1;
}

static void say(const char *s) {
    write(1, s, (unsigned)strlen(s));
}

/* dir (the first len bytes) and name, if it's there */
static int try_in(char *out, const char *dir, size_t len, const char *name) {
    if (len + 1 + strlen(name) + 1 > 144) return 0;
    memcpy(out, dir, len);
    if (len && dir[len - 1] != '\\' && dir[len - 1] != ':') out[len++] = '\\';
    strcpy(out + len, name);
    return access(out, 0) == 0;
}

int main(int argc, char *argv[]) {
    static char ext[144];
    static char *args[64];
    if (!is_386()) {
        say("This core requires a 386 processor or higher.\n");
        return 1;
    }
    /* DOS/32A: beside the core, then on PATH */
    const char *self = argv[0];
    size_t n = strlen(self);
    while (n && self[n - 1] != '\\' && self[n - 1] != ':') n--;
    int found = try_in(ext, self, n, "DOS32A.EXE");
    for (const char *path = getenv("PATH"); !found && path && *path; ) {
        const char *end = strchr(path, ';');
        size_t len = end ? (size_t)(end - path) : strlen(path);
        if (len) found = try_in(ext, path, len, "DOS32A.EXE");
        if (!end) break;
        path = end + 1;
    }
    if (!found) {
        say("This core needs DOS32A.EXE, beside it or on PATH.\n");
        return 1;
    }
    if (!getenv("DOS32A")) putenv("DOS32A=/QUIET");   /* (no banner, unless asked) */
    int k = 0;
    args[k++] = ext;
    args[k++] = argv[0];
    for (int i = 1; i < argc && k < 63; i++) args[k++] = argv[i];
    args[k] = NULL;
    int r = spawnv(P_WAIT, ext, (const char *const *)args);
    if (r == -1) {
        say("This core's DOS/32A could not be started.\n");
        return 1;
    }
    return r;
}
