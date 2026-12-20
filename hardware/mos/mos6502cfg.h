#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "gemu/display.h"
#include "gemu/serial.h"
#include "mos6502.h"

#define MOS_ATARI_MAX_DRIVES 8   /* Atari 810s on the SIO bus: D1: to D8: */

/* GEMU's hardware/mos/mos6502cfg.h: the mos family's configuration, as far
 * as the machines here use it (the generic machine, the Apple I, the KIM-1,
 * 5 Clown, Magic Fly, the Atari 2600, the Atari 400/800 and the NES). */

typedef enum {
    MOS_MACHINE_GENERIC,
    MOS_MACHINE_NES,    /* Nintendo Entertainment System */
    MOS_MACHINE_APPLE1, /* Apple I */
    MOS_MACHINE_KIM1,   /* MOS KIM-1 single-board computer */
    MOS_MACHINE_5CLOWN,  /* IGS "Five Clown" arcade video poker (dual 6502) */
    MOS_MACHINE_MAGICFLY, /* misc/magicfly.cpp hardware: Magic Fly, 7 e Mezzo */
    MOS_MACHINE_ATARI2600, /* Atari 2600 VCS (6507 + TIA + 6532 RIOT) */
    MOS_MACHINE_ATARI400, /* Atari 400 (6502 + ANTIC/GTIA/POKEY) */
} MosMachineType;

typedef enum {
    MOS_CPU_6502,
    MOS_CPU_2A03,   /* Ricoh 2A03: 6502 without decimal mode, built into NES */
    MOS_CPU_2A07,   /* Ricoh 2A07: PAL NES CPU/APU, no decimal mode */
    MOS_CPU_6501,   /* 6800-pinout predecessor; same ISA as 6502 */
    MOS_CPU_6507,   /* 28-pin 6502: 13 address pins (8 KB), no IRQ/NMI pins */
    MOS_CPU_UA6527P, /* UMC UA6527P: the Dendy's 2A03 clone (NTSC APU, clock /15) */
} MosCpuType;

/* Give a CPU core the pin and ALU differences of a -cpu choice. */
static inline void mos_cpu_apply(Mos6502 *cpu, MosCpuType type) {
    cpu->decimal_disable = type == MOS_CPU_2A03 || type == MOS_CPU_2A07 || type == MOS_CPU_UA6527P;
    cpu->addr_mask       = type == MOS_CPU_6507 ? 0x1FFFu : 0xFFFFu;
    cpu->no_int_pins     = type == MOS_CPU_6507;
}

/* -device crt / -device cheap-crt (NES only): one decode quality at a
 * time.  (GEMU16: not yet; the setup refuses them.) */
typedef enum {
    MOS_CRT_NONE,
    MOS_CRT_CHEAP,
    MOS_CRT_COMB,
} MosCrtType;

typedef enum {
    MOS_VGA_NONE,
    MOS_VGA_RP2C02,  /* Ricoh RP2C02 - NES PPU */
    MOS_VGA_RP2C04_0004,  /* Ricoh RP2C04-0004 - VS. System RGB PPU */
} MosVgaType;

typedef enum {
    MOS_SOUND_NONE,
    MOS_SOUND_2A03,             /* Ricoh 2A03 built-in APU */
    MOS_SOUND_PCSPK,            /* magicfly/7mezzo: 1-bit delta-sigma bitstream DAC */
    MOS_SOUND_TIA,              /* Atari 2600 TIA audio */
} MosSoundType;

/* Composable arcade sound cards (-soundhw ay8910,msm6295: 5clown's), ORed
 * into MosConfig.sound_hw_mask. */
#define MOS_SOUNDHW_AY8910  0x01u
#define MOS_SOUNDHW_OKI6295 0x02u

/* Atari 2600 controller ports (-device cx40 / cx10 / cx30). */
typedef enum {
    A2600_CTRL_NONE = 0,
    A2600_CTRL_CX40,     /* CX40 joystick (1978) */
    A2600_CTRL_CX10,     /* CX10 joystick (1977) - electrically the same as a CX40 */
    A2600_CTRL_CX30,     /* CX30 paddle pair */
} A2600Controller;

#define A2600_PORTS 2

typedef enum {
    NES_DEVICE_NONE = 0,
    NES_DEVICE_CONTROLLER,  /* NES Standard Controller */
    NES_DEVICE_ZAPPER,      /* NES Zapper light gun */
    NES_DEVICE_KEYBOARD,    /* Famicom Keyboard */
    NES_DEVICE_ROB,         /* R.O.B. (Robotic Operating Buddy) */
    NES_DEVICE_ROB_FAMICOM, /* Family Computer Robot */
    NES_DEVICE_FC2_MIC,     /* Famicom Controller 2 with built-in microphone */
    NES_DEVICE_MOUSE,       /* UM6578/PS/2-compatible mouse */
    NES_DEVICE_SNES_CONTROLLER, /* Super NES controller through an adapter (input/snes_pad.h) */
} NesDeviceType;

#define NES_PORTS 2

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
    MosVgaType      vga;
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
    const char     *cart_path;   /* cartridge file (the Ataris', the NES's .nes) */
    bool            fds_enabled; /* Famicom Disk System addon active        */
    MosCrtType      crt_type;    /* -device crt / cheap-crt */
    bool            atari810;    /* Atari 810 SIO floppy drives attached    */
    int             atari810_given; /* -device atari810 given this many times */
    bool            axlon1056;   /* 48K base + 1008K Axlon-compatible RAM    */
    const char     *fda_path;    /* NES FDS disk image path (NULL = no disk) */
    /* Atari 810 drives D1:..D8: (with atari810): how many (0: just D1:),
     * and each one's disk at start - path NULL for none */
    int             atari_drives;
    struct { const char *path; bool readonly, snapshot; }
                    atari_disk[MOS_ATARI_MAX_DRIVES];
    bool            generic_keyboard; /* -device keyboard: host ASCII/QWERTY keyboard */
    bool            is_7mezzo;   /* MOS_MACHINE_MAGICFLY game variant: "7 e Mezzo" vs Magic Fly */
    NesDeviceType   ports[NES_PORTS]; /* devices on controller ports 1-2 */
    int             n_ports;          /* how many ports were explicitly assigned */
    bool            famicom_keyboard; /* Family BASIC keyboard on the expansion port */
    A2600Controller a2600_ports[A2600_PORTS]; /* Atari 2600 left/right controller jacks */
    int             n_a2600_ports;
    bool            is_secam;    /* SECAM TV (Atari 2600: 8-colour palette) */
    bool            is_pal;      /* a PAL TV (also set for the Dendy): 312 lines, 50 Hz */
    bool            is_dendy;    /* the Dendy Famiclone (the NES's timing: machine_nes.c's nes_regions) */
    bool            is_arcade;   /* NES-based arcade cabinet (VS. System) - coin-op, DIP switches */
    bool            devices_none; /* -device none: suppress default input devices */
    const char     *machine_opts; /* -M NAME,OPTS: the OPTS (the NES's settings: machine_nes.c) */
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
