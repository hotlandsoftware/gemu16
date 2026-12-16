/* The 6502's save state: see mos6502_state.h. */
#include "mos6502_state.h"
#include "gemu/dev/state.h"

#define M(member) (ok &= GEMU_STATE_MEMBER(d, prefix, x, member))

/* Mos6502, in order (GEMU's mos6502_state.c).  Excluded: the bus (mem_read,
 * mem_write, mem_ud, mem, direct: the machine's wiring), data_bus (the
 * machine's to keep) and the trap (the machine's, set again by it).  The
 * counts' high words follow them. */
bool mos6502_state_add(GemuDevice *d, const char *prefix, Mos6502 *x) {
    bool ok = true;
    M(A); M(X); M(Y); M(SP); M(PC); M(P);
    M(cycle_count); M(insn_count); M(cycle_hi); M(insn_hi);
    M(irq); M(nmi);
    M(decimal_disable); M(addr_mask); M(no_int_pins); M(dummy_cycles);
    M(dummy_addr); M(cycle_polling);
    M(poll_nmi); M(poll_irq);
    M(rdy_halted);
    return ok;
}
