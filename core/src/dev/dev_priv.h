/* Shared between the files of core/src/dev. */
#pragma once
#include <stdio.h>
#include "gemu/dev/device.h"
#include "gemu/dev/space.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/line.h"
#include "gemu/dev/state.h"

/* stream.c's mixer */
typedef struct {
    uint32_t  rate;
    unsigned  channels;
    void    (*sink)(void *ud, const float *samples, size_t frames);
    void     *sink_ud;
    uint64_t  out_pos;          /* output samples made (an absolute index) */
    bool      synced;
    float    *mix;
    size_t    mix_cap;
    FILE     *wav;
    uint64_t  wav_frames;
} GemuMixer;

/* line.c's part of the machine */
typedef struct {
    GemuLine   *outs;
    GemuLineIn *ins;
} GemuLines;

#include "gemu/dev/option.h"

/* ── Per device (GemuDevice.core) ── */

#define GEMU_STATE_NAME_MAX 64
typedef struct GemuStateItem {
    char      name[GEMU_STATE_NAME_MAX];
    void     *ptr;                    /* memory items */
    uint32_t  elem, count;            /* (block items: elem the blocks' total) */
    void *const *blocks;              /* block items (gemu_state_add_blocks): */
    unsigned  nblocks;                /* elem * count / nblocks bytes each */
    void    (*save)(void *ud, GemuStateWriter *w);       /* custom items */
    bool    (*check)(void *ud, GemuStateReader *r);
    bool    (*load)(void *ud, GemuStateReader *r);
    void     *ud;
    unsigned  load_mark;
    /* table items (gemu_state_add_table): custom, with ud = the item */
    uint8_t  *base;
    size_t    stride;
    const GemuStateField *fields;
    size_t    nfields;
    struct GemuStateItem *next;
} GemuStateItem;

typedef union {
    int32_t  i;
    bool     b;
    uint32_t size;
    int      choice;
    char    *str;
} GemuOptVal;

struct GemuDeviceCore {
    GemuStateItem *items, *items_tail;
    unsigned       nitems;
    char           state_error[128];  /* a bad gemu_state_add, reported at start */
    GemuOptVal    *opt;               /* one per type->options entry */
    bool          *given;
    unsigned       nopt;
    unsigned       ntimers, nexecs;   /* to number the device's timers and executors */
    unsigned       load_mark;         /* state.c: matched in the current check */
};

/* option.c: parse d->opts against d->type->options into d->core (false:
 * gemu_machine_error says why); free the values. */
bool gemu_options_parse(GemuDevice *d, const char *opts);
void gemu_options_free(GemuDevice *d);
/* state.c: free a device's state items. */
void gemu_state_free_items(GemuDevice *d);

/* ── Timers (scheduler.c; state.c saves them) ── */

struct GemuTimer {
    GemuMachine *m;
    GemuDevice  *owner;
    unsigned     index;              /* the owner's nth timer: its name in states */
    void       (*cb)(void *ud, int param);
    void        *ud;
    int          param;
    bool         on;
    GemuTime     deadline;
    uint32_t     seq;
    unsigned     hidx;               /* in the heap, while on */
    /* periodic: in picoseconds, or in cycles of hz from anchor */
    GemuTime     period;
    uint32_t     hz, period_cycles;
    uint64_t     k;
    GemuTime     anchor;
    GemuTimer   *next, *prev;        /* all timers */
    unsigned     load_mark;
};

/* scheduler.c's part of the machine */
typedef struct {
    GemuTime      now;            /* the machine time */
    GemuTime      cur;            /* gemu_now() outside a run: now, or a timer's deadline */
    GemuTimer   **heap;           /* running timers, by (deadline, seq) */
    unsigned      nheap, cap;
    uint32_t      seq;
    GemuTimer    *timers;         /* all of them */
    GemuExecutor *execs, *execs_tail;
    unsigned      nexecs;
    GemuExecutor *running;        /* the executor inside its run, or NULL */
    GemuTime      slice_end;
    GemuTime      quantum;
    bool          stop;
    bool          in_run;         /* inside gemu_machine_run_until */
    bool          paced;          /* gemu_machine_pace: anchored */
    uint32_t      pace_host_ms;   /* host time at the anchor */
    GemuTime      pace_machine;   /* machine time at the anchor */
} GemuSched;

struct GemuMachine {
    char       *name;
    GemuDevice  root;
    bool        inited;           /* gemu_machine_init has run every init */
    bool        started;          /* ... and gemu_machine_start the power-on reset */
    char        error[256];
    GemuSpace  *spaces;           /* space.c: newest first */
    GemuSched   sched;
    GemuLines   lines;
    struct GemuScreen *screens;   /* screen.c: in the order made */
    struct GemuStream *streams;   /* stream.c: in the order made */
    GemuMixer   mixer;
    unsigned    load_epoch;       /* state.c: marks what a load has matched */
};

/* device.c: the machine's error message (gemu_machine_error). */
void gemu_machine_set_error(GemuMachine *m, const char *fmt, ...);
/* ... and p, or the end of the program when it's NULL: for the memory the
 * core can't go on without (GEMU aborts). */
void *gemu_dev_need(void *p);

/* space.c: free the machine's spaces (after its devices are gone). */
void gemu_space_free_all(GemuMachine *m);
/* scheduler.c: free the machine's timers and executors; a device's (on
 * destroy); and after a load, rebuild the heap from the timers' fields. */
void gemu_sched_free_all(GemuMachine *m);
void gemu_sched_remove_device(GemuDevice *d);
void gemu_sched_rebuild_heap(GemuMachine *m);
/* line.c: drop a device's lines (on destroy), and all of them. */
void gemu_lines_remove_device(GemuDevice *d);
void gemu_lines_free_all(GemuMachine *m);

/* ── State streams (state.c) ── */

struct GemuStateWriter {
    uint8_t *buf;
    uint32_t len, cap;                /* (in memory: at most STATE_MAX) */
    bool     failed;                  /* out of memory, or the file failed */
    FILE    *f;                       /* set: written straight to it (len is its offset) */
};

/* (huge: a state from a file may be more than 64 KB) */
struct GemuStateReader {
    const uint8_t __huge *p;
    uint32_t       left;
    char           why[160];      /* gemu_state_refuse(): a check's reason */
};

void gemu_sw_u8(GemuStateWriter *w, uint8_t v);
void gemu_sw_u64(GemuStateWriter *w, uint64_t v);
void gemu_sw_str(GemuStateWriter *w, const char *s);
bool gemu_sr_u8(GemuStateReader *r, uint8_t *v);
bool gemu_sr_u64(GemuStateReader *r, uint64_t *v);
bool gemu_sr_str(GemuStateReader *r, char *buf, size_t cap);   /* false if too long */

/* Each module's section: save, and load in two passes - check (apply =
 * false: match everything, change nothing, set gemu_machine_error on a
 * mismatch) then apply.  `epoch` marks what the check matched. */
void gemu_sched_state_save(GemuMachine *m, GemuStateWriter *w);
bool gemu_sched_state_load(GemuMachine *m, GemuStateReader *r, bool apply, unsigned epoch);
void gemu_lines_state_save(GemuMachine *m, GemuStateWriter *w);
bool gemu_lines_state_load(GemuMachine *m, GemuStateReader *r, bool apply, unsigned epoch);
/* screen.c: drop a device's screens (on destroy), and all of them. */
void gemu_screens_remove_device(GemuDevice *d);
void gemu_screens_free_all(GemuMachine *m);
/* stream.c: drop a device's streams (on destroy), and all of them. */
void gemu_streams_remove_device(GemuDevice *d);
void gemu_streams_free_all(GemuMachine *m);
#ifdef GEMU_REALMODE
/* In real mode device.c reaches those two through these, which stream.c sets
 * when a machine first makes a stream or a mixer output: a machine with no
 * sound (the NES there) then links no stream.c, nor the C library's floating
 * point its mixer brings. */
extern void (*gemu_streams_remove_hook)(GemuDevice *d);
extern void (*gemu_streams_free_hook)(GemuMachine *m);
void gemu_streams_hook(void);
#endif
/* After a load: every stream and the mixer start again from now. */
void gemu_streams_after_load(GemuMachine *m);
/* scheduler.c: a * b / c exactly (c not 0; GEMU's 128-bit arithmetic),
 * saturating at 2^64 - 1; *rem (if not NULL): the remainder. */
uint64_t gemu_muldiv_rem(uint64_t a, uint32_t b, uint32_t c, uint32_t *rem);
