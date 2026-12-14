/* The CDP1802 as a core device: see cdp1802_dev.h. */
#include "cdp1802_dev.h"
#include "gemu/dev/state.h"
#include <stdio.h>

typedef struct {
    Cdp1802       cpu;
    GemuExecutor *exec;
    unsigned    (*run)(void *ud, unsigned n);
    void         *ud;
    uint32_t      run_start;
} Cpu;

Cdp1802 *gemu_cdp1802(GemuDevice *d) { return &((Cpu *)d->priv)->cpu; }

/* Cdp1802, in order; not mem (the machine's), memory_addr (an OUT's) or the
 * wiring. */
#define M(member) (ok &= GEMU_STATE_MEMBER(d, "", x, member))
static bool cpu_init(GemuDevice *d) {
    Cdp1802 *x = gemu_cdp1802(d);
    cdp1802_init(x, NULL);
    bool ok = true;
    M(D); M(DF); M(B); M(R); M(P); M(X); M(N); M(I); M(T); M(IE); M(Q); M(EF);
    M(state); M(exec_left); M(idle); M(init_pending);
    M(dma_out_pending); M(irq_pending); M(dma_next); M(dma_count); M(cycle_count); M(insn_count);
    return ok;
}
#undef M

static void cpu_describe(GemuDevice *d, char *buf, size_t len) {
    const Cdp1802 *c = gemu_cdp1802(d);
    snprintf(buf, len, "P %X (PC %04X)  X %X  D %02X  DF %d  Q %d  IE %d  EF %d%d%d%d\n"
             "machine cycle %lu, instruction %lu%s%s%s",
             c->P, c->R[c->P], c->X, c->D, c->DF, c->Q, c->IE,
             c->EF[0], c->EF[1], c->EF[2], c->EF[3],
             (unsigned long)c->cycle_count, (unsigned long)c->insn_count,
             c->idle ? ", idle" : "", c->dma_count ? ", DMA queued" : "",
             c->irq_pending ? ", interrupt requested" : "");
}

const GemuDeviceType gemu_cdp1802_type = {
    .name = "cdp1802", .desc = "RCA CDP1802 COSMAC CPU", .size = sizeof(Cpu),
    .init = cpu_init, .describe = cpu_describe,
};

static uint32_t exec_run(void *ud, uint32_t budget) {
    Cpu *c = ((GemuDevice *)ud)->priv;
    uint32_t done = 0;
    (void)budget;
    c->run_start = c->cpu.cycle_count;
    while (done < gemu_executor_budget(c->exec)) {
        uint32_t left = gemu_executor_budget(c->exec) - done;
        unsigned n = left > 0x7FFF ? 0x7FFF : (unsigned)left;
        done += c->run ? c->run(c->ud, n) : cdp1802_run(&c->cpu, n);
    }
    return done;
}

static uint32_t exec_elapsed(void *ud) {
    const Cpu *c = ((GemuDevice *)ud)->priv;
    return c->cpu.cycle_count - c->run_start;
}

GemuExecutor *gemu_cdp1802_exec(GemuDevice *d, uint32_t hz,
                                unsigned (*run)(void *ud, unsigned n), void *ud) {
    Cpu *c = d->priv;
    static const GemuExecutorOps ops = { exec_run, exec_elapsed };
    c->run = run;
    c->ud = ud;
    if (!c->exec) c->exec = gemu_executor_new(d, hz, &ops, d);
    return c->exec;
}
