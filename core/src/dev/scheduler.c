/* Time, timers and executors: see gemu/dev/scheduler.h. */
#include "dev_priv.h"
#include "gemu/util.h"
#include <stdlib.h>
#include <string.h>

/* ── Conversions ──────────────────────────────────────────────────────────────
 * a * b / d exactly, as GEMU's 128-bit arithmetic has it, in digits of 16
 * bits: with the 286's 32 / 16 division that's at most eight of them.  Every
 * divisor fits 32 bits: a clock, or 10^12 = 2^12 * 5^12, the 2^12 a shift. */

#define PS_DIV 244140625UL      /* 5^12 */
#define PS_SHIFT 12
#define DIGITS 8

/* hi:lo / d (hi < d): the quotient in the low word, the remainder in the high */
#ifdef __386__
/* (32-bit: the C, which is the one instruction there) */
static uint32_t div32(uint16_t hi, uint16_t lo, uint16_t d) {
    uint32_t n = (uint32_t)hi << 16 | lo;
    return (n / d) | (n % d) << 16;
}
#else
extern uint32_t div32(uint16_t hi, uint16_t lo, uint16_t d);
#pragma aux div32 = "div bx" parm [dx] [ax] [bx] value [dx ax] modify exact [ax dx];
#endif

/* out = a * b (below 2^128) */
static void mul(uint16_t out[DIGITS], uint64_t a, uint64_t b) {
    const uint16_t *x = (const uint16_t *)&a, *y = (const uint16_t *)&b;
    memset(out, 0, DIGITS * sizeof *out);
    for (int i = 0; i < 4; i++) {
        uint16_t carry = 0;
        if (!x[i]) continue;
        for (int j = 0; j < 4; j++) {
            uint32_t v = (uint32_t)x[i] * y[j] + out[i + j] + carry;
            out[i + j] = (uint16_t)v;
            carry = (uint16_t)(v >> 16);
        }
        out[i + 4] = carry;
    }
}

/* u /= d; returns the remainder.  (Knuth's algorithm D, two-digit divisor.) */
static uint32_t divide(uint16_t u[DIGITS], uint32_t d) {
    int i = DIGITS;
    while (i && !u[i - 1]) i--;                    /* leading zeros stay */
    if (d < 0x10000UL) {
        uint16_t r = 0;
        while (i--) {
            uint32_t q = div32(r, u[i], (uint16_t)d);
            u[i] = (uint16_t)q;
            r = (uint16_t)(q >> 16);
        }
        return r;
    }
    unsigned shift = 0;
    while (!(d & 0x80000000UL)) { d <<= 1; shift++; }
    uint16_t d1 = (uint16_t)(d >> 16), d0 = (uint16_t)d;
    /* the dividend shifted the same way, as it goes: what comes out at the
     * top is the first remainder */
    uint32_t r = 0;
    if (shift) {
        if (i < DIGITS) i++;
        else r = u[i - 1] >> (16 - shift);
    }
    while (i--) {
        uint16_t x = u[i];
        if (shift) x = (uint16_t)(x << shift | (i ? u[i - 1] >> (16 - shift) : 0));
        uint16_t r1 = (uint16_t)(r >> 16), r0 = (uint16_t)r, q;
        uint32_t left;                             /* r - q * d1 */
        if (r1 >= d1) {
            q = 0xFFFF;
            left = (uint32_t)r0 + d1;
        } else {
            uint32_t v = div32(r1, r0, d1);
            q = (uint16_t)v;
            left = v >> 16;
        }
        uint32_t p = (uint32_t)q * d0;
        while (left < 0x10000UL && p > (left << 16 | x)) {
            q--;
            p -= d0;
            left += d1;
        }
        r = (left << 16 | x) - p;
        u[i] = q;
    }
    return r >> shift;
}

static uint64_t value(const uint16_t u[DIGITS]) {
    if (u[4] | u[5] | u[6] | u[7])
        return GEMU_TIME_NEVER;                    /* more than 64 bits: saturates */
    return *(const uint64_t *)u;
}

GemuTime gemu_clocks(uint32_t hz, uint64_t cycles) {
    uint16_t u[DIGITS];
    if (!hz)
        return GEMU_TIME_NEVER;
    mul(u, cycles, GEMU_PS_PER_SEC);
    divide(u, hz);
    return value(u);
}

/* t * hz / 10^12; *rest: not exactly */
static uint64_t cycles(uint32_t hz, GemuTime t, bool *rest) {
    uint16_t u[DIGITS];
    mul(u, t, hz);
    *rest = (u[0] & ((1u << PS_SHIFT) - 1)) != 0;
    for (int i = 0; i < DIGITS; i++)
        u[i] = (uint16_t)(u[i] >> PS_SHIFT | (i + 1 < DIGITS ? u[i + 1] << (16 - PS_SHIFT) : 0));
    if (divide(u, PS_DIV)) *rest = true;
    return value(u);
}

uint64_t gemu_muldiv_rem(uint64_t a, uint32_t b, uint32_t c, uint32_t *rem) {
    uint16_t u[DIGITS];
    mul(u, a, b);
    uint32_t r = divide(u, c);
    if (rem) *rem = r;
    return value(u);
}

uint64_t gemu_cycles_in(uint32_t hz, GemuTime t) {
    bool rest;
    return cycles(hz, t, &rest);
}

uint64_t gemu_cycles_to(uint32_t hz, GemuTime t) {
    bool rest;
    uint64_t n = cycles(hz, t, &rest);
    return rest && n != GEMU_TIME_NEVER ? n + 1 : n;
}

static GemuTime add_sat(GemuTime a, GemuTime b) {
    return a > GEMU_TIME_NEVER - b ? GEMU_TIME_NEVER : a + b;
}

/* ── Executors' time ──────────────────────────────────────────────────────── */

static GemuTime exec_time(const GemuExecutor *e) {
    uint64_t c = e->cycles;
    if (e->running && e->ops.elapsed)
        c += e->ops.elapsed(e->ud);
    return add_sat(e->anchor, gemu_clocks(e->hz, c));
}

GemuTime gemu_now(GemuMachine *m) {
    GemuSched *s = &m->sched;
    return s->running ? exec_time(s->running) : s->cur;
}

GemuTime gemu_machine_time(GemuMachine *m) { return m->sched.now; }

GemuTime gemu_executor_time(const GemuExecutor *e) {
    return e->suspended ? e->machine->sched.cur : exec_time(e);
}

/* Cycles e may run in its current run to reach the slice end. */
static uint32_t budget_to(const GemuExecutor *e, GemuTime end) {
    if (end <= e->anchor)
        return 0;
    /* signed: mid-run after a clock change, cycles is "minus the cycles run
     * so far" (see gemu_executor_set_clock) */
    int64_t d = (int64_t)(gemu_cycles_to(e->hz, end - e->anchor) - e->cycles);
    return d <= 0 ? 0 : d > (int64_t)0xFFFFFFFFUL ? 0xFFFFFFFFUL : (uint32_t)d;
}

/* A deadline before the end of the running slice shortens it. */
static void shorten_slice(GemuSched *s, GemuTime deadline) {
    if (!s->running || deadline >= s->slice_end)
        return;
    s->slice_end = deadline;
    GemuExecutor *e = s->running;
    uint32_t b = budget_to(e, deadline);
    uint32_t el = e->ops.elapsed ? e->ops.elapsed(e->ud) : 0;
    e->budget = b > el ? b : el;
}

/* ── The timer heap ───────────────────────────────────────────────────────── */

static bool before(const GemuTimer *a, const GemuTimer *b) {
    return a->deadline < b->deadline || (a->deadline == b->deadline && a->seq < b->seq);
}

static void heap_set(GemuSched *s, unsigned i, GemuTimer *t) {
    s->heap[i] = t;
    t->hidx = i;
}

static void sift_up(GemuSched *s, unsigned i) {
    GemuTimer *t = s->heap[i];
    while (i) {
        unsigned p = (i - 1) / 2;
        if (!before(t, s->heap[p]))
            break;
        heap_set(s, i, s->heap[p]);
        i = p;
    }
    heap_set(s, i, t);
}

static void sift_down(GemuSched *s, unsigned i) {
    GemuTimer *t = s->heap[i];
    for (;;) {
        unsigned c = 2 * i + 1;
        if (c >= s->nheap)
            break;
        if (c + 1 < s->nheap && before(s->heap[c + 1], s->heap[c]))
            c++;
        if (!before(s->heap[c], t))
            break;
        heap_set(s, i, s->heap[c]);
        i = c;
    }
    heap_set(s, i, t);
}

static void heap_remove(GemuSched *s, GemuTimer *t) {
    unsigned i = t->hidx;
    GemuTimer *last = s->heap[--s->nheap];
    if (i < s->nheap) {
        heap_set(s, i, last);
        sift_down(s, i);
        sift_up(s, last->hidx);
    }
}

static void heap_push(GemuSched *s, GemuTimer *t) {
    if (s->nheap == s->cap) {
        unsigned n = s->cap ? s->cap * 2 : 32;
        GemuTimer **h = gemu_dev_need(realloc(s->heap, n * sizeof *h));
        s->heap = h;
        s->cap = n;
    }
    heap_set(s, s->nheap++, t);
    sift_up(s, s->nheap - 1);
}

static void arm(GemuTimer *t, GemuTime deadline) {
    GemuSched *s = &t->m->sched;
    if (t->on)
        heap_remove(s, t);
    t->on = true;
    t->deadline = deadline;
    t->seq = ++s->seq;
    heap_push(s, t);
    shorten_slice(s, deadline);
}

/* ── Timers ───────────────────────────────────────────────────────────────── */

GemuTimer *gemu_timer_new(GemuDevice *d, void (*cb)(void *ud, int param), void *ud) {
    if (!d || !cb)
        return NULL;
    GemuTimer *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    GemuSched *s = &d->machine->sched;
    t->m = d->machine;
    t->owner = d;
    t->index = d->core ? d->core->ntimers++ : 0;
    t->cb = cb;
    t->ud = ud;
    t->deadline = GEMU_TIME_NEVER;
    t->next = s->timers;
    if (s->timers)
        s->timers->prev = t;
    s->timers = t;
    return t;
}

void gemu_timer_free(GemuTimer *t) {
    if (!t)
        return;
    GemuSched *s = &t->m->sched;
    gemu_timer_stop(t);
    if (t->prev) t->prev->next = t->next;
    else         s->timers = t->next;
    if (t->next) t->next->prev = t->prev;
    free(t);
}

void gemu_timer_start(GemuTimer *t, GemuTime delay, GemuTime period, int param) {
    t->param = param;
    t->period = period;
    t->hz = 0;
    arm(t, add_sat(gemu_now(t->m), delay));
}

void gemu_timer_start_clocks(GemuTimer *t, uint32_t hz, uint32_t delay,
                             uint32_t period, int param) {
    if (!hz) {
        gemu_timer_stop(t);
        return;
    }
    t->param = param;
    t->period = 0;
    t->hz = hz;
    t->anchor = gemu_now(t->m);
    t->k = delay;
    t->period_cycles = period;
    arm(t, add_sat(t->anchor, gemu_clocks(hz, delay)));
}

void gemu_timer_stop(GemuTimer *t) {
    if (!t->on)
        return;
    heap_remove(&t->m->sched, t);
    t->on = false;
    t->deadline = GEMU_TIME_NEVER;
}

bool gemu_timer_running(const GemuTimer *t) { return t->on; }
GemuTime gemu_timer_expires(const GemuTimer *t) { return t->on ? t->deadline : GEMU_TIME_NEVER; }

GemuTime gemu_timer_remaining(const GemuTimer *t) {
    if (!t->on)
        return GEMU_TIME_NEVER;
    GemuTime now = gemu_now(t->m);
    return t->deadline > now ? t->deadline - now : 0;
}

/* Fire every timer due by the machine time. */
static void fire_due(GemuSched *s) {
    while (s->nheap && s->heap[0]->deadline <= s->now && !s->stop) {
        GemuTimer *t = s->heap[0];
        GemuTime due = t->deadline;
        s->cur = due;
        /* re-arm before the callback, which may stop or restart it */
        if (t->hz && t->period_cycles) {
            t->k += t->period_cycles;
            arm(t, add_sat(t->anchor, gemu_clocks(t->hz, t->k)));
        } else if (!t->hz && t->period) {
            arm(t, add_sat(due, t->period));
        } else {
            gemu_timer_stop(t);
        }
        t->cb(t->ud, t->param);
    }
    s->cur = s->now;
}

/* ── Executors ────────────────────────────────────────────────────────────── */

GemuExecutor *gemu_executor_new(GemuDevice *d, uint32_t hz, const GemuExecutorOps *ops,
                                void *ud) {
    if (!d || !hz || !ops || !ops->run)
        return NULL;
    GemuExecutor *e = calloc(1, sizeof *e);
    if (!e)
        return NULL;
    GemuSched *s = &d->machine->sched;
    e->machine = d->machine;
    e->device = d;
    e->index = d->core ? d->core->nexecs++ : 0;
    e->ops = *ops;
    e->ud = ud;
    e->hz = hz;
    e->anchor = gemu_now(d->machine);
    if (s->execs_tail) s->execs_tail->next = e;
    else               s->execs = e;
    s->execs_tail = e;
    s->nexecs++;
    return e;
}

void gemu_executor_free(GemuExecutor *e) {
    if (!e)
        return;
    GemuSched *s = &e->machine->sched;
    if (e->running)
        return;                     /* not from inside its own run */
    GemuExecutor *prev = NULL;
    for (GemuExecutor *x = s->execs; x; prev = x, x = x->next)
        if (x == e) {
            if (prev) prev->next = e->next;
            else      s->execs = e->next;
            if (s->execs_tail == e)
                s->execs_tail = prev;
            s->nexecs--;
            break;
        }
    free(e);
}

void gemu_executor_set_clock(GemuExecutor *e, uint32_t hz) {
    if (!hz || hz == e->hz)
        return;
    uint32_t el = e->running && e->ops.elapsed ? e->ops.elapsed(e->ud) : 0;
    e->anchor = exec_time(e);
    /* the run's cycles so far are already in the anchor: when it returns,
     * cycles += done leaves the cycles after the change */
    e->cycles = 0 - (uint64_t)el;
    e->hz = hz;
    if (e->running) {
        uint32_t b = budget_to(e, e->machine->sched.slice_end);
        e->budget = b > el ? b : el;
    }
}

void gemu_executor_suspend(GemuExecutor *e, bool on) {
    if (on == e->suspended)
        return;
    if (on) {
        e->suspended = true;
        gemu_executor_yield(e);
    } else {
        e->suspended = false;
        e->anchor = gemu_now(e->machine);
        e->cycles = 0;
    }
}

void gemu_executor_yield(GemuExecutor *e) {
    if (e->running)
        e->budget = 0;
}

/* ── Running ──────────────────────────────────────────────────────────────── */

void gemu_machine_set_quantum(GemuMachine *m, GemuTime q) { m->sched.quantum = q; }

void gemu_machine_stop(GemuMachine *m) {
    GemuSched *s = &m->sched;
    s->stop = true;
    if (s->running)
        gemu_executor_yield(s->running);
}

GemuTime gemu_machine_next_deadline(GemuMachine *m) {
    GemuSched *s = &m->sched;
    return s->nheap ? s->heap[0]->deadline : GEMU_TIME_NEVER;
}

bool gemu_machine_run_until(GemuMachine *m, GemuTime t) {
    GemuSched *s = &m->sched;
    s->stop = false;
    s->in_run = true;
    fire_due(s);
    while (s->now < t && !s->stop) {
        GemuTime end = t;
        if (s->nheap && s->heap[0]->deadline < end)
            end = s->heap[0]->deadline;
        if (end - s->now > GEMU_SEC(1))           /* budgets are 32-bit */
            end = s->now + GEMU_SEC(1);
        if (s->quantum && s->nexecs > 1 && s->quantum < end - s->now)
            end = s->now + s->quantum;
        s->slice_end = end;
        for (GemuExecutor *e = s->execs; e && !s->stop; e = e->next) {
            if (e->suspended)
                continue;
            uint32_t b = budget_to(e, s->slice_end);
            if (!b)
                continue;          /* already there (overshot last time) */
            e->budget = b;
            e->running = true;
            s->running = e;
            uint32_t done = e->ops.run(e->ud, b);
            s->running = NULL;
            e->running = false;
            e->cycles += done;
            e->budget = 0;
        }
        /* a timer started during the slice may have moved its end in; a
         * stop leaves the time where the executors got to */
        GemuTime reached = s->slice_end;
        if (s->stop)
            for (GemuExecutor *e = s->execs; e; e = e->next)
                if (!e->suspended && exec_time(e) < reached)
                    reached = exec_time(e);
        if (reached > s->now)
            s->now = reached;
        s->cur = s->now;
        fire_due(s);
    }
    s->in_run = false;
    return !s->stop;
}

void gemu_sched_free_all(GemuMachine *m) {
    GemuSched *s = &m->sched;
    while (s->timers)
        gemu_timer_free(s->timers);
    while (s->execs)
        gemu_executor_free(s->execs);
    free(s->heap);
    s->heap = NULL;
    s->nheap = s->cap = 0;
}

void gemu_sched_remove_device(GemuDevice *d) {
    GemuSched *s = &d->machine->sched;
    for (GemuTimer *t = s->timers, *n; t; t = n) {
        n = t->next;
        if (t->owner == d)
            gemu_timer_free(t);
    }
    for (GemuExecutor *e = s->execs, *n; e; e = n) {
        n = e->next;
        if (e->device == d)
            gemu_executor_free(e);
    }
}

void gemu_sched_rebuild_heap(GemuMachine *m) {
    GemuSched *s = &m->sched;
    s->nheap = 0;
    for (GemuTimer *t = s->timers; t; t = t->next)
        if (t->on)
            heap_push(s, t);
}

#ifndef GEMU_LITE      /* (GEMU Lite has no save states: dev/state.c) */
/* ── Save state ───────────────────────────────────────────────────────────── */

void gemu_sched_state_save(GemuMachine *m, GemuStateWriter *w) {
    GemuSched *s = &m->sched;
    gemu_sw_u64(w, s->now);
    gemu_sw_u64(w, s->seq);
    uint64_t n = 0;
    for (GemuTimer *t = s->timers; t; t = t->next)
        n++;
    gemu_sw_u64(w, n);
    for (GemuTimer *t = s->timers; t; t = t->next) {
        gemu_sw_str(w, t->owner->path);
        gemu_sw_u64(w, t->index);
        gemu_sw_u8(w, t->on);
        gemu_sw_u64(w, t->deadline);
        gemu_sw_u64(w, t->seq);
        gemu_sw_u64(w, t->period);
        gemu_sw_u64(w, t->hz);
        gemu_sw_u64(w, t->k);
        gemu_sw_u64(w, t->period_cycles);
        gemu_sw_u64(w, t->anchor);
        gemu_sw_u64(w, (uint64_t)(int64_t)t->param);
    }
    gemu_sw_u64(w, s->nexecs);
    for (GemuExecutor *e = s->execs; e; e = e->next) {
        gemu_sw_str(w, e->device->path);
        gemu_sw_u64(w, e->index);
        gemu_sw_u64(w, e->hz);
        gemu_sw_u64(w, e->anchor);
        gemu_sw_u64(w, e->cycles);
        gemu_sw_u8(w, e->suspended);
    }
}

static GemuTimer *find_timer(GemuSched *s, const char *path, uint64_t index) {
    for (GemuTimer *t = s->timers; t; t = t->next)
        if (t->index == index && !strcmp(t->owner->path, path))
            return t;
    return NULL;
}

static GemuExecutor *find_exec(GemuSched *s, const char *path, uint64_t index) {
    for (GemuExecutor *e = s->execs; e; e = e->next)
        if (e->index == index && !strcmp(e->device->path, path))
            return e;
    return NULL;
}

#define BAD() do { gemu_machine_set_error(m, "state: the scheduler section is damaged"); return false; } while (0)

bool gemu_sched_state_load(GemuMachine *m, GemuStateReader *r, bool apply, unsigned epoch) {
    GemuSched *s = &m->sched;
    uint64_t now, seq, n;
    if (!gemu_sr_u64(r, &now) || !gemu_sr_u64(r, &seq) || !gemu_sr_u64(r, &n))
        BAD();
    uint64_t live = 0;
    for (GemuTimer *t = s->timers; t; t = t->next)
        live++;
    if (n != live) {
        gemu_machine_set_error(m, "state: %lu timers saved, %lu in this machine",
                               (unsigned long)n, (unsigned long)live);
        return false;
    }
    for (uint64_t i = 0; i < n; i++) {
        char path[GEMU_DEVICE_PATH_MAX];
        uint64_t index, deadline, tseq, period, hz, k, pc, anchor, param;
        uint8_t on;
        if (!gemu_sr_str(r, path, sizeof path) || !gemu_sr_u64(r, &index) || !gemu_sr_u8(r, &on) ||
            !gemu_sr_u64(r, &deadline) || !gemu_sr_u64(r, &tseq) || !gemu_sr_u64(r, &period) ||
            !gemu_sr_u64(r, &hz) || !gemu_sr_u64(r, &k) || !gemu_sr_u64(r, &pc) ||
            !gemu_sr_u64(r, &anchor) || !gemu_sr_u64(r, &param))
            BAD();
        GemuTimer *t = find_timer(s, path, index);
        if (!t) {
            gemu_machine_set_error(m, "state: %s has no timer %lu here",
                                   path[0] ? path : "(machine)", (unsigned long)index);
            return false;
        }
        if (!apply) {
            if (t->load_mark == epoch)
                BAD();                          /* saved twice */
            t->load_mark = epoch;
            continue;
        }
        t->on = on;
        t->deadline = deadline;
        t->seq = (uint32_t)tseq;
        t->period = period;
        t->hz = (uint32_t)hz;
        t->k = k;
        t->period_cycles = (uint32_t)pc;
        t->anchor = anchor;
        t->param = (int)(int64_t)param;
    }
    if (!gemu_sr_u64(r, &n))
        BAD();
    if (n != s->nexecs) {
        gemu_machine_set_error(m, "state: %lu executors saved, %u in this machine",
                               (unsigned long)n, s->nexecs);
        return false;
    }
    for (uint64_t i = 0; i < n; i++) {
        char path[GEMU_DEVICE_PATH_MAX];
        uint64_t index, hz, anchor, cycles;
        uint8_t susp;
        if (!gemu_sr_str(r, path, sizeof path) || !gemu_sr_u64(r, &index) || !gemu_sr_u64(r, &hz) ||
            !gemu_sr_u64(r, &anchor) || !gemu_sr_u64(r, &cycles) || !gemu_sr_u8(r, &susp))
            BAD();
        GemuExecutor *e = find_exec(s, path, index);
        if (!e || !hz) {
            gemu_machine_set_error(m, "state: %s has no executor %lu here",
                                   path[0] ? path : "(machine)", (unsigned long)index);
            return false;
        }
        if (!apply) {
            if (e->load_mark == epoch)
                BAD();
            e->load_mark = epoch;
            continue;
        }
        e->hz = (uint32_t)hz;
        e->anchor = anchor;
        e->cycles = cycles;
        e->suspended = susp;
    }
    if (r->left)
        BAD();
    if (apply) {
        s->now = s->cur = now;
        s->seq = (uint32_t)seq;
        gemu_sched_rebuild_heap(m);
    }
    return true;
}
#undef BAD

#endif

/* ── Real-time pacing ─────────────────────────────────────────────────────── */

static uint32_t to_ms(GemuTime t) { return (uint32_t)gemu_cycles_in(1000, t); }

void gemu_machine_pace_reset(GemuMachine *m) { m->sched.paced = false; }

GemuTime gemu_machine_pace(GemuMachine *m, GemuTime slack) {
    GemuSched *s = &m->sched;
    uint32_t now = gemu_host_ms();
    if (!s->paced || s->now < s->pace_machine) {
        s->paced = true;
        s->pace_host_ms = now;
        s->pace_machine = s->now;
        return 0;
    }
    long late = (long)(now - (s->pace_host_ms + to_ms(s->now - s->pace_machine)));
    if (late < 0) {
        gemu_sleep_ms((unsigned)-late);
        return GEMU_MSEC(-late);
    }
    if ((uint32_t)late > (slack ? to_ms(slack) : 250)) {   /* far behind: start over from here */
        s->pace_host_ms = now;
        s->pace_machine = s->now;
    }
    return 0;
}
