/* The 6502 as a core device: see mos6502_dev.h. */
#include "mos6502_dev.h"
#include "mos6502cfg.h"
#include "mos6502_state.h"
#include "gemu/dev/line.h"
#include "gemu/dev/option.h"
#include "gemu/dev/state.h"
#include <stdio.h>

typedef struct {
    Mos6502        cpu;
    GemuLineIn    *nmi, *irq;
    GemuExecutor  *exec;
    uint32_t     (*run)(void *ud, uint32_t n);
    void          *ud;
    uint32_t       run_start;
} Cpu;

Mos6502 *gemu_mos6502(GemuDevice *d) { return &((Cpu *)d->priv)->cpu; }

static void nmi_in(void *ud, int idx, bool level) {
    (void)idx;
    if (level) ((Cpu *)ud)->cpu.nmi = true;
}
static void irq_in(void *ud, int idx, bool level) {
    (void)idx;
    ((Cpu *)ud)->cpu.irq = level;
}

/* The variants: the option's names, and the MosCpuType each is. */
static const char *const variants[] = { "6502", "2a03", "2a07", "6501", "6507", "ua6527p", NULL };
static const MosCpuType variant_types[] = { MOS_CPU_6502, MOS_CPU_2A03, MOS_CPU_2A07, MOS_CPU_6501,
                                            MOS_CPU_6507, MOS_CPU_UA6527P };

void gemu_mos6502_variant_opts(char *buf, size_t len, MosCpuType type) {
    const char *name = variants[0];
    for (size_t i = 0; i < sizeof variant_types / sizeof variant_types[0]; i++)
        if (variant_types[i] == type) name = variants[i];
    snprintf(buf, len, "variant=%s", name);
}
static const GemuOptionDef cpu_opts[] = {
    { "variant", "6502 variant (pins, decimal mode)", GEMU_OPT_CHOICE, "6502", 0, 0, variants },
    { NULL, NULL, 0, NULL, 0, 0, NULL },
};

static bool cpu_init(GemuDevice *d) {
    Cpu *c = d->priv;
    Mos6502 *x = &c->cpu;
    mos6502_init(x);
    mos_cpu_apply(x, variant_types[gemu_opt_choice(d, "variant")]);
    return mos6502_state_add(d, "", x) &&
           (c->nmi = gemu_line_in(d, "nmi", nmi_in, c, 0)) != NULL &&
           (c->irq = gemu_line_in(d, "irq", irq_in, c, 0)) != NULL;
}

static void cpu_describe(GemuDevice *d, char *buf, size_t len) {
    const Mos6502 *c = gemu_mos6502(d);
    snprintf(buf, len, "PC %04X  A %02X  X %02X  Y %02X  SP %02X  P %02X\n"
             "cycle %llu, instruction %llu%s%s",
             c->PC, c->A, c->X, c->Y, c->SP, c->P,
             (unsigned long long)mos6502_cycles(c), (unsigned long long)mos6502_insns(c),
             c->nmi ? ", NMI pending" : "", c->irq ? ", /IRQ low" : "");
}

const GemuDeviceType gemu_mos6502_type = {
    .name = "mos6502", .desc = "MOS 6502 CPU", .size = sizeof(Cpu), .init = cpu_init,
    .describe = cpu_describe, .options = cpu_opts,
};

static uint32_t exec_run(void *ud, uint32_t budget) {
    Cpu *c = ((GemuDevice *)ud)->priv;
    (void)budget;
    c->run_start = c->cpu.cycle_count;
    while (c->cpu.cycle_count - c->run_start < gemu_executor_budget(c->exec)) {
        uint32_t left = gemu_executor_budget(c->exec) - (c->cpu.cycle_count - c->run_start);
        if (c->run) c->run(c->ud, left);
        else        mos6502_run(&c->cpu, left);
    }
    return c->cpu.cycle_count - c->run_start;
}

static uint32_t exec_elapsed(void *ud) {
    const Cpu *c = ((GemuDevice *)ud)->priv;
    return c->cpu.cycle_count - c->run_start;
}

GemuExecutor *gemu_mos6502_exec(GemuDevice *d, uint32_t hz,
                                uint32_t (*run)(void *ud, uint32_t n), void *ud) {
    Cpu *c = d->priv;
    static const GemuExecutorOps ops = { exec_run, exec_elapsed };
    c->run = run;
    c->ud = ud;
    if (!c->exec) c->exec = gemu_executor_new(d, hz, &ops, d);
    return c->exec;
}
