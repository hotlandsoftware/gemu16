#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "gemu/display.h"
#include "gemu/serial.h"
#include "mos6502.h"

/* GEMU's hardware/mos/mos6502cfg.h: the mos family's configuration, as far
 * as the machines here use it (the generic machine, the Apple I, the KIM-1,
 * 5 Clown and Magic Fly). */

typedef enum {
    MOS_MACHINE_GENERIC,
    MOS_MACHINE_APPLE1, /* Apple I */
    MOS_MACHINE_KIM1,   /* MOS KIM-1 single-board computer */
    MOS_MACHINE_5CLOWN,  /* IGS "Five Clown" arcade video poker (dual 6502) */
    MOS_MACHINE_MAGICFLY, /* misc/magicfly.cpp hardware: Magic Fly, 7 e Mezzo */
} MosMachineType;

typedef enum {
    MOS_CPU_6502,
    MOS_CPU_2A03,   /* Ricoh 2A03: 6502 without decimal mode, built into NES */
    MOS_CPU_2A07,   /* Ricoh 2A07: PAL NES CPU/APU, no decimal mode */
    MOS_CPU_6501,   /* 6800-pinout predecessor; same ISA as 6502 */
    MOS_CPU_6507,   /* 28-pin 6502: 13 address pins (8 KB), no IRQ/NMI pins */
} MosCpuType;

/* Give a CPU core the pin and ALU differences of a -cpu choice. */
static inline void mos_cpu_apply(Mos6502 *cpu, MosCpuType type) {
    cpu->decimal_disable = type == MOS_CPU_2A03 || type == MOS_CPU_2A07;
    cpu->addr_mask       = type == MOS_CPU_6507 ? 0x1FFFu : 0xFFFFu;
    cpu->no_int_pins     = type == MOS_CPU_6507;
}

typedef enum {
    MOS_SOUND_NONE,
    MOS_SOUND_PCSPK,            /* magicfly/7mezzo: 1-bit delta-sigma bitstream DAC */
} MosSoundType;

/* Composable arcade sound cards (-soundhw ay8910,msm6295: 5clown's), ORed
 * into MosConfig.sound_hw_mask. */
#define MOS_SOUNDHW_AY8910  0x01u
#define MOS_SOUNDHW_OKI6295 0x02u

typedef enum {
    MOS_CG_AUTO,
    MOS_CG_CM2140,
    MOS_CG_CM2140_COMPAT,
} MosCharGenType;

#define MOS_MAX_ROM_LOADS 8

typedef struct {
    const char *path;
    const char *region;
    uint32_t    addr;
} MosRomLoad;

typedef struct MosConfig {
    MosRomLoad      roms[MOS_MAX_ROM_LOADS];
    int             n_roms;
    MosMachineType  machine;
    MosCpuType      cpu;
    GemuDisplayType display_type;
    int             display_scale;
    bool            no_shutdown;
    bool            has_start_addr;
    uint16_t        start_addr;
    MosSoundType    sound;
    bool            sound_explicit; /* -soundhw given */
    uint32_t        sound_hw_mask; /* MOS_SOUNDHW_* bits (5clown: AY8910/OKI6295) */
    MosCharGenType  char_gen;
    bool            char_gen_explicit;
    bool            is_7mezzo;   /* MOS_MACHINE_MAGICFLY game variant: "7 e Mezzo" vs Magic Fly */
    bool            devices_none; /* -device none: suppress default input devices */
    const char     *machine_opts; /* -M NAME,OPTS: the OPTS */
    const char     *machine_name; /* the -M machine (an alias: its own name), NULL = the main one */
    bool            kim_keyboard; /* KIM-1: -device kim-keypad */
    bool            want_wozmon;  /* -device wozmon: WozMon patched into the KIM-1's ROM at $1AA0 */
    bool            a1ci;         /* Apple I Cassette Interface attached */
    GemuSerial     *serial;      /* serial terminal attached to this machine (NULL = none) */
    const char     *tape_path;   /* cassette tape image, NULL = none */
    uint16_t        tape_addr;   /* Apple I load address for raw tapes */
    bool            tape_addr_explicit; /* Apple I: true if -tape gave ADDR:FILE explicitly */
    uint32_t        mem_size;  /* RAM in bytes (0 = the machine's default) */
    const char     *symbols_path; /* -symbols FILE: assembler labels for the monitor */
} MosConfig;
