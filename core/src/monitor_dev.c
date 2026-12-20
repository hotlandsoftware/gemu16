/* The monitor and core machines (the gemu/dev/ headers): info qtree / mtree / <path>,
 * "space:addr" for the memory commands, save states.  See
 * gemu_monitor_attach_machine() in gemu/monitor.h.  GEMU's monitor_dev.c;
 * its device types' own commands and its mixer (wavcapture) aren't here:
 * the machine records its sound itself (gemu_monitor_set_wav). */
#include "monitor_priv.h"
#include "gemu/dev/device.h"
#include "gemu/dev/option.h"
#include "gemu/dev/space.h"
#include "gemu/dev/state.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* ── Attaching ────────────────────────────────────────────────────────────── */

void gemu_monitor_attach_machine(GemuMonitor *mon, GemuMachine *m, const char *default_space) {
    if (!mon)
        return;
    mon->machine = m;
    snprintf(mon->default_space, sizeof mon->default_space, "%s",
             m && default_space ? default_space : "");
}

/* ── info qtree / mtree / <path> ──────────────────────────────────────────── */

static void print_clock(GemuMonitor *mon, uint32_t hz) {
    if (hz >= 1000000UL)
        mon_printf(mon, "  %lu.%06lu MHz", (unsigned long)(hz / 1000000UL),
                   (unsigned long)(hz % 1000000UL));
    else if (hz)
        mon_printf(mon, "  %lu Hz", (unsigned long)hz);
}

static void qtree(GemuMonitor *mon, GemuDevice *d, int depth) {
    if (depth == 0) {
        mon_printf(mon, "machine %s\n", gemu_machine_name(d->machine));
    } else {
        mon_printf(mon, "%*s%s  (%s)", depth * 2, "", d->name, d->type->name);
        if (d->clock_hz)
            print_clock(mon, d->clock_hz);
        if (d->opts && d->opts[0])
            mon_printf(mon, "  %s", d->opts);
        if (!d->started)
            mon_printf(mon, "  [not started]");
        mon_printf(mon, "\n");
    }
    for (GemuDevice *c = d->first_child; c; c = c->next_sibling)
        qtree(mon, c, depth + 1);
}

static int digits_for(unsigned bits) { return (int)((bits + 3) / 4); }

static int cmp_map(const void *a, const void *b) {
    const GemuMapping *x = *(GemuMapping *const *)a, *y = *(GemuMapping *const *)b;
    if (x->base != y->base) return x->base < y->base ? -1 : 1;
    if (x->priority != y->priority) return x->priority > y->priority ? -1 : 1;
    return x->seq < y->seq ? -1 : 1;
}

static void mtree(GemuMonitor *mon) {
    GemuSpace *s = gemu_space_first(mon->machine);
    if (!s) {
        mon_printf(mon, "(no address spaces)\n");
        return;
    }
    for (; s; s = gemu_space_next(s)) {
        unsigned bits = gemu_space_addr_bits(s);
        int w = digits_for(bits);
        mon_printf(mon, "%s: %u-bit addresses, %u-bit data, %s-endian\n", gemu_space_name(s),
                   bits, gemu_space_data_bits(s),
                   gemu_space_endian(s) == GEMU_BIG_ENDIAN ? "big" : "little");
        size_t n = 0;
        for (GemuMapping *m = gemu_space_mappings(s); m; m = m->next)
            n++;
        GemuMapping **v = n ? malloc(n * sizeof *v) : NULL;
        if (n && !v)
            return;
        n = 0;
        for (GemuMapping *m = gemu_space_mappings(s); m; m = m->next)
            v[n++] = m;
        qsort(v, n, sizeof *v, cmp_map);
        if (!n)
            mon_printf(mon, "  (nothing mapped)\n");
        for (size_t i = 0; i < n; i++) {
            GemuMapping *m = v[i];
            const char *kind;
            if (m->ram)
                kind = (m->flags & GEMU_MAP_READONLY) ? "rom" :
                       (m->flags & GEMU_MAP_WRITEONLY) ? "ram (write-only)" : "ram";
            else {
                bool r = m->h.r8 || m->h.r16 || m->h.r32;
                bool wr = m->h.w8 || m->h.w16 || m->h.w32;
                kind = r && wr ? "i/o" : r ? "i/o (read-only)" : "i/o (write-only)";
            }
            mon_printf(mon, "  %0*lx-%0*lx  %-16s prio %d%s%s%s%s\n",
                       w, (unsigned long)m->base, w, (unsigned long)(m->base + m->size - 1),
                       kind, m->priority,
                       (m->flags & GEMU_MAP_SHARED) ? " shared" : "",
                       m->enabled ? "" : " disabled",
                       m->name[0] ? "  " : "", m->name);
        }
        free(v);
        uint32_t base, size, mask;
        for (unsigned i = 0; gemu_space_mirror_get(s, i, &base, &size, &mask); i++)
            mon_printf(mon, "  %0*lx-%0*lx  mirror (address & %0*lx)\n",
                       w, (unsigned long)base, w, (unsigned long)(base + size - 1),
                       w, (unsigned long)mask);
    }
}

static void describe(GemuMonitor *mon, GemuDevice *d) {
    char *buf = malloc(2048);
    if (!buf)
        return;
    gemu_device_describe(d, buf, 2048);
    if (!d->type) {
        mon_printf(mon, "%s\n", buf);
        free(buf);
        return;
    }
    mon_printf(mon, "%s: %s%s%s\n", d->path, d->type->name, d->type->desc ? " - " : "",
               d->type->desc ? d->type->desc : "");
    uint32_t hz = gemu_device_clock(d);
    if (hz) {
        mon_printf(mon, "  clock");
        print_clock(mon, hz);
        mon_printf(mon, "%s\n", d->clock_hz ? "" : " (inherited)");
    }
    for (const GemuOptionDef *o = d->type->options; o && o->name; o++) {
        mon_printf(mon, "  %s=", o->name);
        switch (o->kind) {
        case GEMU_OPT_INT:  mon_printf(mon, "%ld", (long)gemu_opt_int(d, o->name)); break;
        case GEMU_OPT_BOOL: mon_printf(mon, "%s", gemu_opt_bool(d, o->name) ? "on" : "off"); break;
        case GEMU_OPT_SIZE: mon_printf(mon, "%lu", (unsigned long)gemu_opt_size(d, o->name)); break;
        default:            mon_printf(mon, "%s", gemu_opt_str(d, o->name)); break;
        }
        mon_printf(mon, "%s\n", gemu_opt_given(d, o->name) ? "" : " (default)");
    }
    /* the hook's text, indented (it may span lines) */
    if (d->type->describe && buf[0]) {
        for (char *line = buf, *nl; line && *line; line = nl) {
            nl = strchr(line, '\n');
            if (nl)
                *nl++ = 0;
            mon_printf(mon, "  %s\n", line);
        }
    }
    free(buf);
}

bool mon_dev_info(GemuMonitor *mon, const char *sub, const char *rest) {
    if (!mon->machine)
        return false;
    if (!strcmp(sub, "qtree")) {
        qtree(mon, gemu_machine_root(mon->machine), 0);
        return true;
    }
    if (!strcmp(sub, "mtree")) {
        mtree(mon);
        return true;
    }
    (void)rest;
    GemuDevice *d = gemu_device_find(mon->machine, sub);
    if (!d || !d->type)
        return false;
    describe(mon, d);
    return true;
}

void mon_dev_info_help(GemuMonitor *mon, void (*row)(GemuMonitor *, const char *, const char *)) {
    if (!mon->machine)
        return;
    row(mon, "info qtree", "show the device tree");
    row(mon, "info mtree", "show each address space's mappings");
    row(mon, "info <device path>", "describe one device (paths from 'info qtree')");
}

/* ── Memory views on spaces ───────────────────────────────────────────────── */

static bool space_read(void *ud, uint64_t addr, uint8_t *v) {
    return gemu_space_peek8(ud, (uint32_t)addr, v);
}
/* An explicit space ("io:60"): the write as the CPU's, devices and all. */
static bool space_write(void *ud, uint64_t addr, uint8_t v) {
    gemu_space_write8(ud, (uint32_t)addr, v);
    return true;
}
/* The default view: where the CPU's write would land in plain memory (RAM,
 * a bank of it), nowhere else - not ROM, nor a device's registers. */
static bool space_write_ram(void *ud, uint64_t addr, uint8_t v) {
    uint32_t avail;
    uint8_t *p = gemu_space_ptr_run(ud, (uint32_t)addr, true, &avail);
    if (!p) return false;
    *p = v;
    return true;
}

static void view_of(GemuSpace *s, GemuMonMemory *v, bool raw_writes) {
    v->read = space_read;
    v->write = raw_writes ? space_write : space_write_ram;
    v->ud = s;
    v->addr_bits = gemu_space_addr_bits(s);
    v->big_endian = gemu_space_endian(s) == GEMU_BIG_ENDIAN;
}

bool mon_dev_has_spaces(const GemuMonitor *mon) {
    return mon->machine && gemu_space_first(mon->machine);
}

static void list_spaces(GemuMonitor *mon, char *buf, size_t len) {
    buf[0] = 0;
    for (GemuSpace *s = mon->machine ? gemu_space_first(mon->machine) : NULL; s;
         s = gemu_space_next(s)) {
        size_t n = strlen(buf);
        snprintf(buf + n, len - n, "%s%s", n ? ", " : "", gemu_space_name(s));
    }
}

bool mon_dev_view(GemuMonitor *mon, const char *cmd, const char *tok, GemuMonMemory *view,
                  const char **addr_text) {
    *addr_text = tok;
    const char *colon = strchr(tok, ':');
    if (colon && mon->machine) {
        char name[32];
        size_t n = (size_t)(colon - tok);
        if (n && n < sizeof name) {
            memcpy(name, tok, n);
            name[n] = 0;
            GemuSpace *s = gemu_space_find(mon->machine, name);
            if (s) {
                view_of(s, view, true);
                *addr_text = colon + 1;
                return true;
            }
            char list[256];
            list_spaces(mon, list, sizeof list);
            mon_printf(mon, "%s: no address space '%s' (spaces: %s)\n", cmd, name,
                       list[0] ? list : "none");
            return false;
        }
    }
    if (mon->has_mem) {
        *view = mon->mem;
        return true;
    }
    if (mon->machine && mon->default_space[0]) {
        GemuSpace *s = gemu_space_find(mon->machine, mon->default_space);
        if (s) {
            view_of(s, view, false);
            return true;
        }
    }
    char list[256];
    list_spaces(mon, list, sizeof list);
    mon_printf(mon, "%s: no default memory; give a space, e.g. %s:%s (spaces: %s)\n", cmd,
               mon->machine && gemu_space_first(mon->machine)
                   ? gemu_space_name(gemu_space_first(mon->machine)) : "space",
               tok, list[0] ? list : "none");
    return false;
}

/* ── Device commands ──────────────────────────────────────────────────────────
 * GEMU's device types can have monitor commands of their own; none of these
 * have. */

bool mon_dev_dispatch(GemuMonitor *mon, const char *verb, const char *args) {
    (void)mon; (void)verb; (void)args;
    return false;
}

void mon_dev_help(GemuMonitor *mon, void (*row)(GemuMonitor *, const char *, const char *)) {
    (void)mon; (void)row;
}

bool mon_dev_help_command(GemuMonitor *mon, const char *word) {
    (void)mon; (void)word;
    return false;
}

/* ── Sound capture ────────────────────────────────────────────────────────── */

/* A command's file argument: "a file name" may be quoted. */
static void file_arg(const char *args, char path[MON_LINE_MAX]) {
    snprintf(path, MON_LINE_MAX, "%s", args);
    size_t n = strlen(path);
    while (n && isspace((unsigned char)path[n - 1]))
        path[--n] = 0;
    if (n >= 2 && path[0] == '"' && path[n - 1] == '"') {
        memmove(path, path + 1, n - 2);
        path[n - 2] = 0;
    }
}

GemuMonCmd mon_dev_wavcapture(GemuMonitor *mon, const char *args) {
    char path[MON_LINE_MAX];
    file_arg(args, path);
    if (!path[0]) {
        mon_printf(mon, "usage: wavcapture <file>\n");
    } else if (mon->has_wav && mon->wav.running(mon->wav.ud)) {
        mon_printf(mon, "wavcapture: already recording (stopcapture first)\n");
    } else if (!mon->has_wav || !mon->wav.start(mon->wav.ud, path)) {
        mon_printf(mon, "wavcapture: can't write %s (or the machine has no sound)\n", path);
    } else {
        mon_printf(mon, "recording the machine's sound to %s\n", path);
    }
    return GEMU_MON_NONE;
}

GemuMonCmd mon_dev_stopcapture(GemuMonitor *mon, const char *args) {
    (void)args;                         /* QEMU's capture index: there is only one */
    if (!mon->has_wav || !mon->wav.stop(mon->wav.ud))
        mon_printf(mon, "stopcapture: not recording\n");
    return GEMU_MON_NONE;
}

/* ── Save state ───────────────────────────────────────────────────────────── *
 *
 * The whole machine (gemu/dev/state.h) to a file and back.  A load checks
 * everything first and changes nothing when the file doesn't fit this
 * machine - another configuration, another disk - saying why. */

GemuMonCmd mon_dev_savevm(GemuMonitor *mon, const char *args) {
    char path[MON_LINE_MAX];
    file_arg(args, path);
    if (!path[0])
        mon_printf(mon, "usage: savevm <file>\n");
    else if (!gemu_machine_save_file(mon->machine, path))
        mon_printf(mon, "savevm: %s\n", gemu_machine_error(mon->machine));
    else
        mon_printf(mon, "saved the machine to %s\n", path);
    return GEMU_MON_NONE;
}

GemuMonCmd mon_dev_loadvm(GemuMonitor *mon, const char *args) {
    char path[MON_LINE_MAX];
    file_arg(args, path);
    if (!path[0])
        mon_printf(mon, "usage: loadvm <file>\n");
    else if (!gemu_machine_load_file(mon->machine, path))
        mon_printf(mon, "loadvm: %s\n", gemu_machine_error(mon->machine));
    else
        mon_printf(mon, "loaded the machine from %s\n", path);
    return GEMU_MON_NONE;
}
