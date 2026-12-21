/*
 * machines.inc - every machine: GEMU_MACHINE(FAMILY, PROGRAM, "name",
 * "description").  FAMILY: the family whose core runs it (GCFAMILY.EXE);
 * the cores (main.c, once per family) take their own family's, the launcher
 * (launcher.c) all of them.  Sorted by name, as -M ? lists them.
 *
 * PROGRAM: the program it is in in the real-mode builds (GPROGRAM.EXE: see
 * src/programs.h; NONE: none).  Real mode has no room for a family's core,
 * so a program there has one machine or a few; the Makefile says which
 * programs are built.
 */
GEMU_MACHINE(MOS, 5CLOWN, "5clown", "Five Clown (1993) [working]")
GEMU_MACHINE(MOS, MFLY, "7mezzo", "7 e Mezzo (alias for magicfly) [working]")
GEMU_MACHINE(RCA, DEST, "altair2", "Cidelsa Altair II (1981)")
GEMU_MACHINE(RCA, ST2, "apollo80", "Academy Apollo 80 (1978) [working]")
GEMU_MACHINE(MOS, APPLE1, "apple1", "Apple I (1976)")
GEMU_MACHINE(MOS, A2600, "atari2600", "Atari 2600/Video Computer System (1977) (NTSC) [working]")
GEMU_MACHINE(MOS, A2600, "atari2600pal", "Atari 2600 Video Computer System (1978) (PAL) [working]")
GEMU_MACHINE(MOS, A2600, "atari2600secam", "Atari 2600 Video Computer System (1983) (SECAM) [working]")
GEMU_MACHINE(MOS, A400, "atari400", "Atari 400 (1979) (OS rev B) [imperfect]")
GEMU_MACHINE(MOS, A400, "atari400a", "Atari 400 (1979) (OS rev A) (alias for atari400) [imperfect]")
GEMU_MACHINE(MOS, A400, "atari800", "Atari 800 (1979) (alias for atari400) [imperfect]")
GEMU_MACHINE(CHIP8, CHIP8, "chip8", "Generic CHIP-8 interpreter [working]")
GEMU_MACHINE(RCA, ST2, "cm1200", "Conic M-1200 (1978) (alias for studio2)")
GEMU_MACHINE(MOS, NES, "dendy", "Dendy NES Famiclone (1992) (alias for nes) [working]")
GEMU_MACHINE(RCA, DEST, "destroyer", "Cidelsa Destroyer (1981)")
GEMU_MACHINE(MOS, FAMI, "famicom", "Nintendo Family Computer (1983) (alias for nes) [working]")
GEMU_MACHINE(MOS, KIM1, "kim1", "KIM-1 single-board computer (1976) [working]")
GEMU_MACHINE(MOS, MFLY, "magicfly", "Magic Fly [working]")
GEMU_MACHINE(MOS, NONE, "mos", "Generic MOS 6502 machine (flat 64 KB) [preliminary]")
GEMU_MACHINE(RCA, ST2, "mpt02", "Victory MPT-02 (1978) (alias for studio2)")
GEMU_MACHINE(RCA, ST2, "mpt02j", "Hanimex MPT-02 (1978) (alias for studio2)")
GEMU_MACHINE(RCA, ST2, "mtc9016", "Mustang 9016 (1978) (alias for studio2)")
GEMU_MACHINE(MOS, NES, "nes", "Nintendo Entertainment System (1985) (NTSC) [working]")
GEMU_MACHINE(MOS, NES, "nespal", "Nintendo Entertainment System (1986) (PAL) (alias for nes) [working]")
GEMU_MACHINE(RCA, PECOM, "pecom32", "Pecom 32 (1985)")
GEMU_MACHINE(RCA, PECOM, "pecom64", "Pecom 64 (1985) (alias for pecom32)")
GEMU_MACHINE(RCA, NONE, "rca", "Generic RCA COSMAC machine (flat 64 KB) [preliminary]")
GEMU_MACHINE(RCA, ST2, "sm1200", "Sheen M1200 (1978) (alias for studio2)")
GEMU_MACHINE(RCA, ST2, "studio2", "RCA Studio II (1977)")
GEMU_MACHINE(RCA, VIP, "vip", "RCA COSMAC VIP (1977)")
GEMU_MACHINE(RCA, ST2, "visicom", "Visicom COM-100 (1978) (alias for studio2) [working]")
GEMU_MACHINE(MOS, VS, "vsskatekids", "VS. Skate Kid Bros. (1988) (arcade hack) (alias for nes) [working]")
GEMU_MACHINE(MOS, VS, "vssmb", "VS. Super Mario Bros. (1986) (arcade) (alias for nes) [working]")
