/*
 * programs.h - the real-mode builds' programs.  Real mode (Windows 3.0's,
 * Windows 2) has no room for a family's core, GCFAMILY.EXE: there a program,
 * GPROGRAM.EXE, has one machine or a few, machines.inc's with that PROGRAM.
 * The Makefile's REAL_PROGRAMS says which are built; each is src/main.c with
 * its family's HAVE_FAMILY (as the family's core) and:
 *
 *   GEMU_ONLY              not every machine: only
 *   WITH_PROGRAM           PROGRAM's (WITH_NES)
 *   GEMU_PROGRAM           its name ("GNES")
 *   GEMU_PROGRAM_DEFAULT   the machine it runs without -M ("nes")
 *
 * Every other build has every machine: WITH_ all of them.
 *
 * GEMU_IN(PROGRAM, ...): the rest, if this build has PROGRAM's machines;
 * GEMU_IN_PROGRAM(...) the same, for a PROGRAM given by a macro's argument.
 */
#ifndef GEMU_PROGRAMS_H
#define GEMU_PROGRAMS_H

#ifndef GEMU_ONLY
#define WITH_5CLOWN
#define WITH_A2600
#define WITH_A400
#define WITH_APPLE1
#define WITH_CHIP8
#define WITH_DEST
#define WITH_FAMI
#define WITH_KIM1
#define WITH_MFLY
#define WITH_NES
#define WITH_NONE                      /* (machines in no program) */
#define WITH_PECOM
#define WITH_ST2
#define WITH_VIP
#define WITH_VS
#endif

#ifdef WITH_5CLOWN
#define GEMU_IN_5CLOWN(...) __VA_ARGS__
#else
#define GEMU_IN_5CLOWN(...)
#endif
#ifdef WITH_A2600
#define GEMU_IN_A2600(...) __VA_ARGS__
#else
#define GEMU_IN_A2600(...)
#endif
#ifdef WITH_A400
#define GEMU_IN_A400(...) __VA_ARGS__
#else
#define GEMU_IN_A400(...)
#endif
#ifdef WITH_APPLE1
#define GEMU_IN_APPLE1(...) __VA_ARGS__
#else
#define GEMU_IN_APPLE1(...)
#endif
#ifdef WITH_CHIP8
#define GEMU_IN_CHIP8(...) __VA_ARGS__
#else
#define GEMU_IN_CHIP8(...)
#endif
#ifdef WITH_DEST
#define GEMU_IN_DEST(...) __VA_ARGS__
#else
#define GEMU_IN_DEST(...)
#endif
#ifdef WITH_FAMI
#define GEMU_IN_FAMI(...) __VA_ARGS__
#else
#define GEMU_IN_FAMI(...)
#endif
#ifdef WITH_KIM1
#define GEMU_IN_KIM1(...) __VA_ARGS__
#else
#define GEMU_IN_KIM1(...)
#endif
#ifdef WITH_MFLY
#define GEMU_IN_MFLY(...) __VA_ARGS__
#else
#define GEMU_IN_MFLY(...)
#endif
#ifdef WITH_NES
#define GEMU_IN_NES(...) __VA_ARGS__
#else
#define GEMU_IN_NES(...)
#endif
#ifdef WITH_NONE
#define GEMU_IN_NONE(...) __VA_ARGS__
#else
#define GEMU_IN_NONE(...)
#endif
#ifdef WITH_PECOM
#define GEMU_IN_PECOM(...) __VA_ARGS__
#else
#define GEMU_IN_PECOM(...)
#endif
#ifdef WITH_ST2
#define GEMU_IN_ST2(...) __VA_ARGS__
#else
#define GEMU_IN_ST2(...)
#endif
#ifdef WITH_VIP
#define GEMU_IN_VIP(...) __VA_ARGS__
#else
#define GEMU_IN_VIP(...)
#endif
#ifdef WITH_VS
#define GEMU_IN_VS(...) __VA_ARGS__
#else
#define GEMU_IN_VS(...)
#endif

#define GEMU_IN(program, ...) GEMU_IN_##program(__VA_ARGS__)

#endif
