/*
 * Running the CHIP-8 interpreter for a frame's instructions: what GEMU's
 * chip8_dev.c does as a core device.  The core's devices and scheduler
 * (gemu/dev) aren't ported: they count picoseconds in 64 bits, with 128-bit
 * products.  With one CPU and one 60 Hz timer they come down to this: run
 * the budget, then the timers tick (chip8_frame() in machine_chip8.c).
 */
#include "chip8.h"

/* Executes translated blocks until the budget is spent or a key wait (Fx0A)
 * stalls it; the rest of the budget is then idle time.  A block that ends
 * past the budget doesn't take the next run's time. */
void chip8_run(Chip8State *s, unsigned budget) {
    uint32_t n = 0;
    while (n < budget && !s->wait_key) {
        GemuTb *tb = gemu_tb_lookup(&s->tb_cache, s->PC);
        if (!tb) tb = chip8_translate_block(s, s->PC);
        if (!tb) break;
        chip8_execute_tb(s, tb);
        n += tb->n_insns;
    }
}
