#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Status register (P) bits: NV-BDIZC */
#define MOS6502_P_C  0x01u  /* Carry */
#define MOS6502_P_Z  0x02u  /* Zero */
#define MOS6502_P_I  0x04u  /* Interrupt disable */
#define MOS6502_P_D  0x08u  /* Decimal */
#define MOS6502_P_B  0x10u  /* Break (set on push; not stored in live P) */
#define MOS6502_P_U  0x20u  /* Unused - always reads 1 */
#define MOS6502_P_V  0x40u  /* Overflow */
#define MOS6502_P_N  0x80u  /* Negative */

/* direct[]: a page the CPU reads or writes in mem itself, without a call */
#define MOS6502_DIRECT_RD 0x01u
#define MOS6502_DIRECT_WR 0x02u

/* GEMU's 6502, cycle for cycle.  What's different here:
 *   - the counts are 32-bit, as a CPU's loop can afford, and cycle_hi /
 *     insn_hi count how many times they went round: mos6502_cycles() and
 *     mos6502_insns() are GEMU's 64-bit counts
 *   - besides GEMU's fast reads (fast_rd, fast_until 32-bit, below) there
 *     is direct[]: pages of mem the CPU reads (and writes) itself instead
 *     of calling mem_read (mem_write); the machine keeps them true to what
 *     the calls would do
 *   - mos6502_run() goes through a run of instructions, stopping before
 *     one at trap_pc when trap_on */
typedef struct Mos6502 {
    uint8_t  A;     /* Accumulator */
    uint8_t  X;     /* X index register */
    uint8_t  Y;     /* Y index register */
    uint8_t  SP;    /* Stack pointer (hardware stack is 0x0100-0x01FF) */
    uint16_t PC;    /* Program counter */
    uint8_t  P;     /* Status flags (NV-BDIZC) */

    uint32_t cycle_count;
    uint32_t insn_count;
    uint32_t cycle_hi, insn_hi;

    uint8_t (*mem_read) (uint16_t addr, void *ud);
    void    (*mem_write)(uint16_t addr, uint8_t val, void *ud);
    void    *mem_ud;
    uint8_t *mem;           /* 64 KB from the start of a segment, for direct[] */
    uint8_t  direct[256];   /* MOS6502_DIRECT_*, by page (all 0: every access a call) */
    /* GEMU's optional reads without a call (fast_rd NULL: none).  While
     * cycle_count, counted for the read, is before fast_until (32-bit: the
     * difference, as int32_t, below 0), a read of a page whose fast_rd
     * entry is set is the host byte there, also stored in *fast_bus, and
     * mem_read isn't called.  The machine keeps them true to what mem_read
     * would do.  (A direct[] page is read from mem first.) */
    const uint8_t *const *fast_rd;
    uint8_t  *fast_bus;
    uint32_t  fast_until;
#ifdef GEMU_REALMODE
    /* (GEMU16 real mode) The same for writes, under the same fast_until,
     * while fast_rd is set (fast_wr NULL: none): a write to a page whose
     * fast_wr entry is set goes to the host byte there, is stored in
     * *fast_bus, and sets *fast_wr_touch; mem_write isn't called. */
    uint8_t *const *fast_wr;
    bool     *fast_wr_touch;
#endif

    bool irq;             /* level-sensitive: true = IRQ line asserted */
    bool nmi;             /* edge-triggered: set to true to request NMI */
    bool decimal_disable; /* true = ignore D flag in ADC/SBC (Ricoh 2A03 behaviour) */

    uint16_t addr_mask;   /* address pins present: 0xFFFF, or 0x1FFF on a 6507 */
    bool no_int_pins;     /* 6507: no IRQ/NMI pins, so irq/nmi are ignored */
    bool dummy_cycles;    /* perform the dummy bus reads of page-crossing and
                             taken-branch cycles instead of only counting them
                             (bank-switching hotspots can see them) */
    uint16_t dummy_addr;  /* internal: address of the next dummy read */
    bool cycle_polling;   /* sample the NMI latch and /IRQ at the end of every
                             cycle and act on the penultimate cycle's sample, as
                             the 6502 does: CLI/SEI/PLP take effect one
                             instruction late, an NMI late in an instruction
                             waits for the next, and an NMI during a BRK or IRQ
                             sequence takes over its vector (the NES) */
    bool poll_nmi[2], poll_irq[2];   /* internal: [0] last cycle, [1] the one before */
    bool rdy_halted;      /* set by the machine when RDY held the CPU (a DMA) during a read */
    uint8_t data_bus;     /* the byte last read or written, direct[] pages too
                             (GEMU's fast_bus; not saved: a machine that needs
                             it keeps its own copy in its state) */

    uint16_t trap_pc;     /* mos6502_run() stops before an instruction here ... */
    bool     trap_on;     /* ... if this is set */
    bool     run_stop;    /* set during mos6502_run() (by a device the CPU wrote
                             to): it stops after this instruction */
} Mos6502;

void mos6502_init (Mos6502 *cpu);
void mos6502_reset(Mos6502 *cpu);
void mos6502_step (Mos6502 *cpu);
/* Instructions until n cycles have gone by (the last may go past), before
 * one at trap_pc (trap_on), or after one that set run_stop.  Returns the
 * cycles that went by. */
uint32_t mos6502_run(Mos6502 *cpu, uint32_t n);
/* GEMU's 64-bit counts. */
uint64_t mos6502_cycles(const Mos6502 *cpu);
uint64_t mos6502_insns(const Mos6502 *cpu);
/* One-line register dump for the monitor's "info cpu". */
void mos6502_format_state(const Mos6502 *cpu, char *buf, size_t len);

/* Disassembler (mos6502_dis.c): one instruction at pc into buf; returns its
 * length.  sym (may be NULL) names an operand address, told how it is used. */
enum { MOS6502_SYM_CODE, MOS6502_SYM_READ, MOS6502_SYM_WRITE };
typedef uint8_t     (*Mos6502PeekFn)(void *ud, uint16_t addr);
typedef const char *(*Mos6502SymFn)(void *ud, uint16_t addr, int access);
int  mos6502_disasm(Mos6502PeekFn peek, void *ud, uint16_t pc, char *buf, size_t len,
                    Mos6502SymFn sym, void *sym_ud);
int  mos6502_insn_len(uint8_t opcode);
