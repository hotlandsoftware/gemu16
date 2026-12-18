/*
 * machines.inc - every machine, the family whose core runs it (GCFAMILY.EXE)
 * and its description: GEMU_MACHINE(FAMILY, "name", "description").  The
 * cores (main.c, once per family) take their own family's; the launcher
 * (launcher.c) all of them.  Sorted by name, as -M ? lists them.
 *
 * GEMU_MACHINE_PM: one not in Windows 3.0 real mode's build (GEMU_REALMODE),
 * where only the VIP fits of the RCA machines (src/rca_setup.c).
 */
#ifdef GEMU_REALMODE
#define GEMU_MACHINE_PM(family, name, desc)
#else
#define GEMU_MACHINE_PM(family, name, desc) GEMU_MACHINE(family, name, desc)
#endif
GEMU_MACHINE(MOS, "5clown", "Five Clown (1993) [working]")
GEMU_MACHINE(MOS, "7mezzo", "7 e Mezzo (alias for magicfly) [working]")
GEMU_MACHINE_PM(RCA, "altair2", "Cidelsa Altair II (1981)")
GEMU_MACHINE_PM(RCA, "apollo80", "Academy Apollo 80 (1978) [working]")
GEMU_MACHINE(MOS, "apple1", "Apple I (1976)")
GEMU_MACHINE(MOS, "atari2600", "Atari 2600/Video Computer System (1977) (NTSC) [working]")
GEMU_MACHINE(MOS, "atari2600pal", "Atari 2600 Video Computer System (1978) (PAL) [working]")
GEMU_MACHINE(MOS, "atari2600secam", "Atari 2600 Video Computer System (1983) (SECAM) [working]")
GEMU_MACHINE(MOS, "atari400", "Atari 400 (1979) (OS rev B) [imperfect]")
GEMU_MACHINE(MOS, "atari400a", "Atari 400 (1979) (OS rev A) (alias for atari400) [imperfect]")
GEMU_MACHINE(MOS, "atari800", "Atari 800 (1979) (alias for atari400) [imperfect]")
GEMU_MACHINE(CHIP8, "chip8", "Generic CHIP-8 interpreter [working]")
GEMU_MACHINE_PM(RCA, "cm1200", "Conic M-1200 (1978) (alias for studio2)")
GEMU_MACHINE(MOS, "dendy", "Dendy NES Famiclone (1992) (alias for nes) [working]")
GEMU_MACHINE_PM(RCA, "destroyer", "Cidelsa Destroyer (1981)")
GEMU_MACHINE(MOS, "famicom", "Nintendo Family Computer (1983) (alias for nes) [working]")
GEMU_MACHINE(MOS, "kim1", "KIM-1 single-board computer (1976) [working]")
GEMU_MACHINE(MOS, "magicfly", "Magic Fly [working]")
GEMU_MACHINE(MOS, "mos", "Generic MOS 6502 machine (flat 64 KB) [preliminary]")
GEMU_MACHINE_PM(RCA, "mpt02", "Victory MPT-02 (1978) (alias for studio2)")
GEMU_MACHINE_PM(RCA, "mpt02j", "Hanimex MPT-02 (1978) (alias for studio2)")
GEMU_MACHINE_PM(RCA, "mtc9016", "Mustang 9016 (1978) (alias for studio2)")
GEMU_MACHINE(MOS, "nes", "Nintendo Entertainment System (1985) (NTSC) [working]")
GEMU_MACHINE(MOS, "nespal", "Nintendo Entertainment System (1986) (PAL) (alias for nes) [working]")
GEMU_MACHINE_PM(RCA, "pecom32", "Pecom 32 (1985)")
GEMU_MACHINE_PM(RCA, "pecom64", "Pecom 64 (1985) (alias for pecom32)")
GEMU_MACHINE(RCA, "rca", "Generic RCA COSMAC machine (flat 64 KB) [preliminary]")
GEMU_MACHINE_PM(RCA, "sm1200", "Sheen M1200 (1978) (alias for studio2)")
GEMU_MACHINE_PM(RCA, "studio2", "RCA Studio II (1977)")
GEMU_MACHINE(RCA, "vip", "RCA COSMAC VIP (1977)")
GEMU_MACHINE_PM(RCA, "visicom", "Visicom COM-100 (1978) (alias for studio2) [working]")
GEMU_MACHINE(MOS, "vsskatekids", "VS. Skate Kid Bros. (1988) (arcade hack) (alias for nes) [working]")
GEMU_MACHINE(MOS, "vssmb", "VS. Super Mario Bros. (1986) (arcade) (alias for nes) [working]")
#undef GEMU_MACHINE_PM
