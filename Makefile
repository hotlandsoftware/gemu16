# GEMU16: builds bin/GEMU.EXE, a 16-bit Windows 3.1 program, and its cores
# (GCCHIP8.EXE, GCRCA.EXE, GCMOS.EXE), on Linux with Open Watcom v2 (AUR:
# openwatcom-v2); and the same for MS-DOS, in bin/dos.
#
#   make                the launcher and the cores, Windows' and DOS's
#   make dos            DOS's alone
#   make check          the tests, 16-bit, in DOSBox-X (check-NAME: one of them;
#                       check-kim1 in Windows 3.1, from $(WIN31)/WINDOWS)
#   make install        copies it and the demos to $(DESTDIR) (default:
#                       ~/dosbox-x/GEMU16, C:\GEMU16 in win31.conf)
#   make install-dos    DOS's, and DOS32A.EXE, to $(DOSDESTDIR) (default:
#                       ~/dosbox-x/GEMUDOS)
#   make realmode       the Windows programs for Windows 3.0's real mode
#                       (win /r) and 8086 PCs, in bin/wr: GEMU.EXE and, for
#                       the cores, programs of a machine or a few
#                       (REAL_PROGRAMS: GNES.EXE ...); not part of all
#   make install-realmode  those, to $(WRDESTDIR) (default: ~/dosbox-x/GEMUWR)
#   make win2           the same for Windows 2.x and Windows/386 2.x, in
#                       bin/w2; not part of all

WATCOM  ?= /opt/watcom
OWBIN   := $(WATCOM)/binl64
export WATCOM
export PATH := $(OWBIN):$(PATH)
DESTDIR ?= $(HOME)/dosbox-x/GEMU16
DOSDESTDIR ?= $(HOME)/dosbox-x/GEMUDOS
WRDESTDIR ?= $(HOME)/dosbox-x/GEMUWR
DOSBOX  ?= dosbox-x
WIN31   ?= $(HOME)/dosbox-x

WINC := $(WATCOM)/h;$(WATCOM)/h/win
INCS := -i=core/include -i=core/src -i=cpu/chip8 -i=cpu/rca -i=vga/rca -i=hardware/rca \
        -i=cpu/mos -i=hardware/mos -i=hardware/machine/mos -i=hardware/device -i=hardware \
        -i=vga/mos -i=hardware/mos/a2600 -i=hardware/machine/mos/a2600 -i=hardware/device/audio \
        -i=audio -i=hardware/mos/nes -i=hardware/machine/mos/nes -i=hardware/device/cart \
        -i=hardware/machine/chip8 -i=hardware/mos/a400 -i=hardware/machine/mos/apple1 \
        -i=hardware/machine/mos/kim1 -i=hardware/machine/rca/vip
# -ml: far code and data; -2: any CPU Windows 3.1 runs on; -zWs: Windows
# prologues, callbacks finding their data segment through SS
CFLAGS := -zq -ml -2 -za99 -wx -we -wcd=303 -ox $(INCS)
WINFLAGS := $(CFLAGS) -bt=windows -zWs
DOSFLAGS := $(CFLAGS) -bt=dos

RCA_SRCS := cpu/rca/cdp1802.c cpu/rca/cdp1802_dev.c vga/rca/cdp1861.c vga/rca/cdp1861_dev.c \
            vga/rca/cdp1869.c vga/rca/cdp1869_dev.c hardware/device/input/rca_keyboard.c \
            hardware/machine/rca/vip/vip_tape.c hardware/device/audio/tone.c \
            hardware/machine/rca/rca_common.c
MOS_SRCS := cpu/mos/mos6502.c cpu/mos/mos6502_dev.c cpu/mos/mos6502_state.c \
            hardware/device/controller/pia6821.c \
            hardware/device/controller/pia6821_dev.c hardware/device/controller/m6530.c \
            hardware/device/controller/m6530_dev.c
# (the OKI: not in the tests but 5 Clown's, which includes okim6295.c)
OKI_SRCS := hardware/device/audio/okim6295.c hardware/device/audio/okim6295_state.c
# The Atari 2600: its RIOT, TIA and cartridges
A2600_SRCS := cpu/mos/mos6502_dis.c hardware/device/controller/m6532.c hardware/device/controller/m6532_state.c \
              hardware/device/audio/tia_sound.c vga/mos/tia.c vga/mos/tia_state.c \
              hardware/machine/mos/a2600/a2600_bus.c hardware/machine/mos/a2600/a2600_cart.c \
              hardware/machine/mos/a2600/a2600_cart_state.c hardware/machine/mos/a2600/a2600_debug.c \
              hardware/machine/mos/a2600/a2600_input.c
# The Atari 400/800: ANTIC/GTIA, POKEY, the PIA's state
A400_SRCS := vga/mos/antic.c vga/mos/antic_state.c hardware/device/audio/pokey.c \
             hardware/device/audio/pokey_state.c hardware/device/controller/pia6821_state.c \
             hardware/machine/mos/a400/a400_cart.c hardware/machine/mos/a400/a400_sio.c
# The Apple I's terminal and monitor, the KIM-1's panel, tape and monitor
APPLE1_SRCS := hardware/machine/mos/apple1/apple1_term.c hardware/machine/mos/apple1/apple1_mon.c
KIM1_SRCS := hardware/machine/mos/kim1/kim1_panel.c hardware/machine/mos/kim1/kim1_tape.c \
             hardware/machine/mos/kim1/kim1_mon.c
# The NES family: its PPU, APU, cartridge boards, FDS, pads
NES_SRCS := vga/mos/rp2c02.c vga/mos/rp2c02_state.c audio/apu2a03.c audio/apu2a03_state.c \
            $(wildcard hardware/device/cart/*.c) \
            hardware/machine/mos/nes/fds.c hardware/machine/mos/nes/fds_hle.c \
            hardware/machine/mos/nes/fds_state.c hardware/device/input/snes_pad.c \
            hardware/machine/mos/nes/nes_vs.c \
            hardware/machine/mos/nes/nes_pins.c hardware/machine/mos/nes/nes_cheats.c \
            hardware/machine/mos/nes/nes_frontend.c hardware/machine/mos/machine_nes.c

# The cores, a program per family (as GEMU's gemu-core-FAMILY, GCFAMILY.EXE
# in its 8.3 builds): src/main.c built once per family with its HAVE_
# define, the family's own sources, and of the shared ones (gemu16.lib)
# what they use.  GEMU.EXE is the launcher (src/launcher.c).
CHIP8_FAM_SRCS := src/chip8_setup.c cpu/chip8/chip8_cpu.c cpu/chip8/chip8_dev.c hardware/machine/chip8/octo.c \
                  hardware/machine/chip8/machine_chip8.c
RCA_FAM_SRCS := src/rca_setup.c $(RCA_SRCS) \
                hardware/machine/rca/machine_vip.c hardware/machine/rca/machine_studio2.c \
                hardware/machine/rca/machine_pecom.c hardware/machine/rca/machine_destroyer.c
MOS_FAM_SRCS := src/mos_setup.c $(MOS_SRCS) $(OKI_SRCS) $(A2600_SRCS) $(A400_SRCS) $(NES_SRCS) \
                $(APPLE1_SRCS) $(KIM1_SRCS) \
                hardware/machine/mos/machine_atari400.c hardware/machine/mos/machine_atari2600.c \
                hardware/machine/mos/machine_apple1.c hardware/machine/mos/machine_mos.c \
                hardware/machine/mos/machine_kim1.c hardware/machine/mos/machine_magicfly.c \
                hardware/machine/mos/machine_5clown.c hardware/device/terminal/vt100.c
DEV_SRCS := $(wildcard core/src/dev/*.c)
SHARED_SRCS := core/src/audio_out_win16.c core/src/state_pages.c hardware/romdb.c core/src/sha256.c \
        core/src/args.c core/src/usage.c core/src/drive.c core/src/beeper.c core/src/console_win16.c core/src/terminal_win16.c core/src/gemu_display.c core/src/title.c \
        core/src/file_chooser.c core/src/win16_dll.c \
        core/src/gemu_display_menu.c core/src/gemu_display_win16.c \
        core/src/gemu_menubar_win16.c core/src/input_dialog_win16.c core/src/list_dialog_win16.c \
        core/src/memory.c core/src/menu.c core/src/monitor.c core/src/monitor_cmds.c \
        core/src/monitor_dev.c core/src/monitor_input.c core/src/monitor_symbols.c \
        core/src/monitor_win16.c core/src/screendump.c \
        core/src/tcg.c core/src/tone_out_win16.c core/src/util.c core/src/video_win16.c core/src/keys.c \
        $(DEV_SRCS)
SHARED_OBJS := $(SHARED_SRCS:%.c=build/%.obj)
FAMILIES := chip8 rca mos
CORES := bin/GCCHIP8.EXE bin/GCRCA.EXE bin/GCMOS.EXE
HDRS := $(shell find core cpu hardware vga audio -name '*.h')

# The monitor, but for its window (tests/mon_stubs.inc)
MON_TEST_SRCS := core/src/monitor.c core/src/monitor_cmds.c core/src/monitor_dev.c \
                 core/src/monitor_input.c core/src/monitor_symbols.c core/src/screendump.c
TEST_SRCS := tests/chip8_core.c cpu/chip8/chip8_cpu.c cpu/chip8/chip8_dev.c \
             hardware/machine/chip8/octo.c core/src/beeper.c core/src/memory.c core/src/tcg.c $(DEV_SRCS) \
             $(MON_TEST_SRCS)
TEST_OBJS := $(TEST_SRCS:%.c=build/dos/%.obj)
VIP_TEST_OBJS := $(patsubst %.c,build/dos/%.obj,tests/vip_core.c $(RCA_SRCS) core/src/state_pages.c core/src/beeper.c \
                 core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
RCA_TEST_OBJS := $(patsubst %.c,build/dos/%.obj,tests/rca_core.c $(RCA_SRCS) core/src/state_pages.c core/src/beeper.c \
                 core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
MOS_TEST_OBJS := $(patsubst %.c,build/dos/%.obj,tests/mos_core.c $(MOS_SRCS) $(APPLE1_SRCS) core/src/state_pages.c core/src/args.c core/src/usage.c core/src/sha256.c hardware/romdb.c \
                 core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
GEN_TEST_OBJS := $(patsubst %.c,build/dos/%.obj,tests/mosgen_core.c $(MOS_SRCS) core/src/state_pages.c core/src/args.c core/src/usage.c \
                 core/src/sha256.c hardware/romdb.c core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
MF_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/magicfly_core.c $(MOS_SRCS) core/src/state_pages.c \
                core/src/args.c core/src/usage.c core/src/drive.c core/src/sha256.c hardware/romdb.c core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
# (Windows programs: GEMU.EXE's objects, and the test)
FC_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/fiveclown_core.c $(MOS_SRCS) \
                hardware/device/audio/okim6295_state.c core/src/state_pages.c \
                core/src/args.c core/src/usage.c core/src/drive.c core/src/sha256.c hardware/romdb.c core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
KIM_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/kim1_core.c $(MOS_SRCS) $(KIM1_SRCS) core/src/state_pages.c core/src/args.c core/src/usage.c core/src/drive.c core/src/sha256.c hardware/romdb.c \
                 core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))
A26_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/atari2600_core.c $(MOS_SRCS) \
                 $(filter-out %/tia_sound.c,$(A2600_SRCS)) hardware/device/audio/tia_sound.c \
                 core/src/state_pages.c core/src/args.c core/src/usage.c core/src/drive.c core/src/sha256.c hardware/romdb.c \
                 core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))

A4_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/atari400_core.c $(MOS_SRCS) $(A400_SRCS) \
                core/src/state_pages.c core/src/args.c core/src/usage.c core/src/drive.c core/src/sha256.c hardware/romdb.c \
                core/src/memory.c core/src/menu.c core/src/gemu_display_menu.c $(DEV_SRCS) $(MON_TEST_SRCS))

NES_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/nes_core.c $(MOS_SRCS) \
                 $(filter-out %/machine_nes.c %/nes_frontend.c,$(NES_SRCS)) \
                 core/src/state_pages.c core/src/args.c core/src/usage.c core/src/drive.c core/src/sha256.c hardware/romdb.c \
                 core/src/memory.c $(DEV_SRCS) $(MON_TEST_SRCS))

NCART_TEST_OBJS := $(patsubst %.c,build/%.obj,tests/nes_cart.c $(wildcard hardware/device/cart/*.c) \
                   core/src/memory.c $(DEV_SRCS))

.PHONY: all dos realmode win2 install-dos install-realmode check check-chip8 check-vip check-rca check-mos check-mosgen check-kim1 check-magicfly check-fiveclown check-atari2600 check-atari400 check-nes check-nes_cart check-snes_pad install clean
.DELETE_ON_ERROR:
all: bin/GEMU.EXE $(CORES) dos

build/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(WINFLAGS) -fo=$@ $<

# The monitor's tables and buffers: out of DGROUP (the stack and the near
# heap's 64 KB), its strings into the code, its arrays into far segments.
MON_OBJS := $(patsubst %,build/core/src/%.obj,monitor monitor_cmds monitor_dev monitor_input \
                                              monitor_symbols monitor_win16 screendump drive)
$(MON_OBJS): WINFLAGS += -zc -zt=32
# ... the help, the setups' tables and the menus' strings (into the code)
CORE_ZC_OBJS := $(patsubst %,build/%.obj,core/src/args core/src/usage src/main_chip8 src/main_rca src/main_mos \
                src/launcher src/chip8_setup src/rca_setup \
                core/src/gemu_display core/src/gemu_display_menu core/src/gemu_display_win16 \
                core/src/gemu_menubar_win16 core/src/input_dialog_win16 core/src/list_dialog_win16 \
                core/src/menu core/src/util)
$(CORE_ZC_OBJS): WINFLAGS += -zc
# The same for the RCA machines' tables (the Pecom's keys, the ROM database)
RCA_MACHINE_OBJS := $(patsubst %,build/hardware/machine/rca/machine_%.obj,studio2 pecom destroyer) \
                    build/hardware/romdb.obj
$(RCA_MACHINE_OBJS): WINFLAGS += -zc -zt=32
# ... and the Apple I's (its font, its help)
MOS_MACHINE_OBJS := build/hardware/machine/mos/machine_apple1.obj build/src/mos_setup.obj \
                    build/hardware/machine/mos/machine_atari2600.obj \
                    build/hardware/machine/mos/machine_atari400.obj \
                    $(A2600_SRCS:%.c=build/%.obj) $(A400_SRCS:%.c=build/%.obj) \
                    $(NES_SRCS:%.c=build/%.obj)
$(MOS_MACHINE_OBJS): WINFLAGS += -zc -zt=32
# The NES's sound as GEMU's: -op, each floating-point result stored as its
# type (GEMU's x86-64 SSE rounds each to float or double; the x87 would
# keep 80 bits between operations)
$(NES_SRCS:%.c=build/%.obj) build/tests/nes_core.obj: WINFLAGS += -op
# ...and the hot paths' small functions inlined (-oe): in Windows' protected
# mode a far call (a segment load) costs the more.  (The 6502's too, for
# every machine: its rd() and wr() at every access.)
build/vga/mos/rp2c02.obj build/audio/apu2a03.obj build/hardware/machine/mos/machine_nes.obj \
build/tests/nes_core.obj build/cpu/mos/mos6502.obj: WINFLAGS += -oe=40
build/tests/kim1_core.obj: WINFLAGS += -zc -zt=32
# (its stand-ins, 28K, are far data)
build/tests/atari2600_core.obj: WINFLAGS += -zt=32
$(MON_TEST_SRCS:%.c=build/dos/%.obj) build/dos/core/src/drive.obj build/dos/tests/vip_core.obj build/dos/tests/chip8_core.obj build/dos/tests/rca_core.obj build/dos/tests/mos_core.obj build/dos/tests/mosgen_core.obj: DOSFLAGS += -zc -zt=32
# (its stand-ins, 40K, are far data: not in the code's segment)
build/tests/magicfly_core.obj: WINFLAGS += -zt=32
# (and 5 Clown's, 72K)
build/tests/fiveclown_core.obj: WINFLAGS += -zt=32

build/dos/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc $(DOSFLAGS) -fo=$@ $<
build/dos/tests/chip8_core.obj: hardware/machine/chip8/machine_chip8.c tests/mon_stubs.inc \
                                 tests/chip8_monitor_script.inc tests/chip8_mon_golden.inc
build/dos/tests/vip_core.obj: hardware/machine/rca/machine_vip.c tests/mon_stubs.inc tests/vip_script.inc tests/vip_golden.inc \
                               tests/vip_monitor_script.inc tests/vip_mon_golden.inc

build/dos/tests/rca_core.obj: hardware/machine/rca/machine_studio2.c hardware/machine/rca/machine_pecom.c \
                             hardware/machine/rca/machine_destroyer.c tests/mon_stubs.inc \
                             tests/rca_script.inc tests/rca_standin.inc tests/rca_golden.inc
build/dos/tests/mos_core.obj: hardware/machine/mos/machine_apple1.c tests/mon_stubs.inc \
                             tests/mos_script.inc tests/mos_standin.inc tests/mos_golden.inc
build/dos/tests/mosgen_core.obj: hardware/machine/mos/machine_mos.c tests/mon_stubs.inc \
                                tests/mosgen_script.inc tests/mosgen_standin.inc tests/mosgen_golden.inc
build/tests/magicfly_core.obj: hardware/machine/mos/machine_magicfly.c hardware/machine/mos/machine_magicfly.h \
                                  tests/mon_stubs.inc tests/magicfly_script.inc tests/magicfly_standin.inc \
                                  tests/magicfly_golden.inc
build/tests/fiveclown_core.obj: hardware/machine/mos/machine_5clown.c hardware/machine/mos/machine_5clown.h \
                                   hardware/device/audio/okim6295.c hardware/device/audio/okim6295.h \
                                   tests/mon_stubs.inc tests/fiveclown_script.inc tests/fiveclown_standin.inc \
                                   tests/fiveclown_golden.inc
build/tests/kim1_core.obj: hardware/machine/mos/machine_kim1.c hardware/machine/mos/machine_kim1.h \
                              hardware/mos/wozmon_rom.h tests/mon_stubs.inc \
                              tests/kim1_script.inc tests/kim1_standin.inc tests/kim1_golden.inc

build/gemu16.res: packaging/windows/gemu16.rc packaging/windows/gemu.ico
	@mkdir -p build
	cd packaging/windows && INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wrc -q -r -bt=windows -fo=$(CURDIR)/$@ gemu16.rc

# main.c, a core's, once per family
build/src/main_%.obj: src/main.c src/machines.inc $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(WINFLAGS) -dHAVE_$(shell echo $* | tr a-z A-Z) -fo=$@ $<
build/src/launcher.obj: src/machines.inc

build/gemu16.lib: $(SHARED_OBJS)
	rm -f $@
	printf '+%s\n' $^ > build/gemu16.lbc
	$(OWBIN)/wlib -q -n $@ @build/gemu16.lbc

# link(EXE, module name, description, objects): a Windows program, the
# shared library's modules it uses, the icon
define link
	@mkdir -p bin
	{ echo "system windows"; echo "name $(1)"; \
	  echo "option quiet, map=build/$(2).map, modname=$(2)"; \
	  echo "option description '$(3)'"; \
	  echo "option stack=16384, heapsize=4096"; \
	  printf 'file %s\n' $(4); \
	  echo "library build/gemu16.lib"; } > build/$(2).lnk
	$(OWBIN)/wlink @build/$(2).lnk
	@# -s0: no fastload section, the code is too big for one; -30: runs on
	@# Windows 3.0 (3.1 programs it refuses); -t: protected mode only (3.0's
	@# real mode, win /r, can't run it: it says so instead)
	$(OWBIN)/wrc -q -bt=windows -s0 -30 -t build/gemu16.res $(1)
endef

bin/GEMU.EXE: build/src/launcher.obj build/gemu16.lib build/gemu16.res
	$(call link,$@,GEMU,GEMU - Generic EMUlator,build/src/launcher.obj)
bin/GCCHIP8.EXE: build/src/main_chip8.obj $(CHIP8_FAM_SRCS:%.c=build/%.obj) build/gemu16.lib build/gemu16.res
	$(call link,$@,GCCHIP8,GEMU core: CHIP-8,$(filter %.obj,$^))
bin/GCRCA.EXE: build/src/main_rca.obj $(RCA_FAM_SRCS:%.c=build/%.obj) build/gemu16.lib build/gemu16.res
	$(call link,$@,GCRCA,GEMU core: RCA COSMAC,$(filter %.obj,$^))
bin/GCMOS.EXE: build/src/main_mos.obj $(MOS_FAM_SRCS:%.c=build/%.obj) build/gemu16.lib build/gemu16.res
	$(call link,$@,GCMOS,GEMU core: MOS 6502,$(filter %.obj,$^))

# The device core's tests, GEMU's own: tests/dev_NAME.c, each a program
DEV_OBJS := $(DEV_SRCS:%.c=build/dos/%.obj)
DEV_TESTS := device option line scheduler space screen state stream
build/dos/tests/dev_%.obj: tests/dev_%.c tests/dev_env.h tests/dev_time.inc $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc $(DOSFLAGS) -fo=$@ $<
build/dos/%.EXE: build/dos/tests/dev_%.obj $(DEV_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=16384 $(patsubst %,file %,$^)
.PRECIOUS: build/dos/tests/dev_%.obj build/dos/%.EXE
$(DEV_TESTS:%=check-%): check-%: build/dos/%.EXE
	tests/run_dos.sh $(DOSBOX) $<

# The Super NES pad's shift register (GEMU's own test)
build/dos/SNESPAD.EXE: build/dos/tests/snes_pad.obj build/dos/hardware/device/input/snes_pad.obj
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$^)

build/dos/C8TEST.EXE: $(TEST_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$(TEST_OBJS))

build/dos/VIPTEST.EXE: $(VIP_TEST_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$(VIP_TEST_OBJS))

build/dos/RCATEST.EXE: $(RCA_TEST_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$(RCA_TEST_OBJS))

build/dos/MOSTEST.EXE: $(MOS_TEST_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$(MOS_TEST_OBJS))

build/dos/GENTEST.EXE: $(GEN_TEST_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$(GEN_TEST_OBJS))

build/MFTEST.EXE: $(MF_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(MF_TEST_OBJS)) library mmsystem, commdlg

build/FCTEST.EXE: $(FC_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(FC_TEST_OBJS)) library mmsystem, commdlg

build/tests/atari2600_core.obj: hardware/machine/mos/machine_atari2600.c tests/mon_stubs.inc \
                                 tests/atari2600_script.inc tests/atari2600_standin.inc \
                                 tests/atari2600_golden.inc

build/A26TEST.EXE: $(A26_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(A26_TEST_OBJS)) library mmsystem, commdlg

# (its stand-ins, 18K, are far data)
build/tests/atari400_core.obj: WINFLAGS += -zt=32
build/tests/atari400_core.obj: hardware/machine/mos/machine_atari400.c tests/mon_stubs.inc \
                                tests/atari400_script.inc tests/atari400_standin.inc \
                                tests/atari400_golden.inc

build/A4TEST.EXE: $(A4_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(A4_TEST_OBJS)) library mmsystem, commdlg

# (its stand-in program and the GEMU's lines, far data)
build/tests/nes_core.obj: WINFLAGS += -zt=32
build/tests/nes_core.obj: hardware/machine/mos/machine_nes.c hardware/machine/mos/nes/nes_frontend.c \
                          tests/mon_stubs.inc tests/nes_script.inc tests/nes_standin.inc \
                          tests/nes_golden.inc

build/NESTEST.EXE: $(NES_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(NES_TEST_OBJS)) library mmsystem, commdlg

build/tests/nes_cart.obj: WINFLAGS += -zt=32
build/NCARTEST.EXE: $(NCART_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(NCART_TEST_OBJS)) library mmsystem, commdlg

build/KIMTEST.EXE: $(KIM_TEST_OBJS)
	$(OWBIN)/wlink op q sys windows name $@ op stack=16384,heapsize=4096 \
	    $(patsubst %,file %,$(KIM_TEST_OBJS)) library mmsystem, commdlg

check: check-chip8 check-vip check-rca check-mos check-mosgen check-kim1 check-magicfly check-fiveclown check-atari2600 check-atari400 check-nes check-nes_cart check-snes_pad $(DEV_TESTS:%=check-%)
check-chip8: build/dos/C8TEST.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/C8TEST.EXE
check-vip: build/dos/VIPTEST.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/VIPTEST.EXE
check-rca: build/dos/RCATEST.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/RCATEST.EXE
check-mos: build/dos/MOSTEST.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/MOSTEST.EXE
check-mosgen: build/dos/GENTEST.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/GENTEST.EXE
check-magicfly: build/MFTEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/MFTEST.EXE
check-fiveclown: build/FCTEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/FCTEST.EXE
check-atari2600: build/A26TEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/A26TEST.EXE
check-atari400: build/A4TEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/A4TEST.EXE
check-nes: build/NESTEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/NESTEST.EXE
check-nes_cart: build/NCARTEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/NCARTEST.EXE
check-snes_pad: build/dos/SNESPAD.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/SNESPAD.EXE
check-kim1: build/KIMTEST.EXE
	tests/run_win.sh $(DOSBOX) $(WIN31) build/KIMTEST.EXE

install: all
	mkdir -p $(DESTDIR)
	cp bin/GEMU.EXE $(CORES) tests/data/chip8/DEMO.8O tests/data/chip8/BEEP.8O \
	   tests/data/rca/VIPDEMO.BIN $(DESTDIR)/

install-dos: dos
	mkdir -p $(DOSDESTDIR)
	cp bin/dos/GEMU.EXE $(DOS_CORES) bin/dos/DOS32A.EXE tests/data/chip8/DEMO.8O \
	   tests/data/chip8/BEEP.8O tests/data/rca/VIPDEMO.BIN $(DOSDESTDIR)/

# ── The real-mode programs (src/programs.h) ──────────────────────────────────
# Real mode (the two builds below) has no room for a family's core: there
# a program, GPROGRAM.EXE, has one machine or a few.  REAL_PROGRAMS: the ones
# built; for each, its family, the machines.inc PROGRAMs it has (_WITH), the
# machine it runs without -M, its description and the sources it needs (its
# family's src/FAMILY_setup.c and src/main.c built for it alone).  Some need
# large-frame EMS, in Windows 2 or 3.0 real mode alike.
REAL_PROGRAMS := GCHIP8 GVIP GST2 GNES
GCHIP8_FAMILY  := chip8
GCHIP8_WITH    := CHIP8
GCHIP8_DEFAULT := chip8
GCHIP8_DESC    := GEMU: CHIP-8
GCHIP8_SRCS    := $(CHIP8_FAM_SRCS)
GVIP_FAMILY    := rca
GVIP_WITH      := VIP
GVIP_DEFAULT   := vip
GVIP_DESC      := GEMU: RCA COSMAC VIP
GVIP_SRCS      := $(filter-out %/machine_pecom.c %/machine_destroyer.c %/machine_studio2.c,$(RCA_FAM_SRCS))
GST2_FAMILY    := rca
GST2_WITH      := ST2
GST2_DEFAULT   := studio2
GST2_DESC      := GEMU: RCA Studio II
GST2_SRCS      := $(filter-out %/machine_pecom.c %/machine_destroyer.c %/machine_vip.c %/vip_tape.c,$(RCA_FAM_SRCS))
GNES_FAMILY    := mos
GNES_WITH      := NES
GNES_DEFAULT   := nes
GNES_DESC      := GEMU: Nintendo Entertainment System
GNES_SRCS      := cpu/mos/mos6502.c cpu/mos/mos6502_dev.c cpu/mos/mos6502_state.c $(NES_SRCS)
# PROGRAM_FIXED: code segments kept fixed (loaded at start, never discarded),
# the ones every emulated instruction runs through: worth it only while they
# fit beside the data (GNES with them: 77 KB fixed, and SMB starts without EMS)
GNES_FIXED     := mos6502_CODE rp2c02_CODE machine_nes_CODE

# The code, moveable (core/include/gemu/codeseg.h): each object's functions
# in OBJECT_CODE (class CODE), its -zc strings and constants in OBJECT_STR
# (class FIXED_CODE); the links (link_wr, link_w2) make class CODE moveable,
# discardable and loaded when called, but the C library's _TEXT
REAL_SEG = -nt=$(basename $(notdir $@))_STR -nc=FIXED_CODE \
           '-dGEMU_CODESEG="$(basename $(notdir $@))_CODE"' -fi=core/include/gemu/codeseg.h

# real_program(BUILD, PROGRAM, FLAGS, LINK'S OTHER INPUTS): BUILD's (wr, w2)
# PROGRAM.EXE, from src/main.c and its family's setup built for it
# (build/BUILD/PROGRAM/: its defines, as src/programs.h says) and its
# sources' objects as BUILD's own
real_defines = -dHAVE_$(shell echo $($(1)_FAMILY) | tr a-z A-Z) -dGEMU_ONLY $(patsubst %,-dWITH_%,$($(1)_WITH)) \
               '-dGEMU_PROGRAM="$(1)"' '-dGEMU_PROGRAM_DEFAULT="$($(1)_DEFAULT)"'
define real_program
build/$(1)/$(2)/main.obj: src/main.c src/machines.inc src/programs.h $$(HDRS) Makefile
	@mkdir -p $$(dir $$@)
	INCLUDE='$$(subst ;,:,$$(WINC))' $$(OWBIN)/wcc $$($(3)) $$(REAL_SEG) -zc -zt=32 $$(call real_defines,$(2)) -fo=$$@ $$<
build/$(1)/$(2)/setup.obj: src/$$($(2)_FAMILY)_setup.c src/programs.h $$(HDRS) Makefile
	@mkdir -p $$(dir $$@)
	INCLUDE='$$(subst ;,:,$$(WINC))' $$(OWBIN)/wcc $$($(3)) $$(REAL_SEG) -zc -zt=32 $$(call real_defines,$(2)) -fo=$$@ $$<
bin/$(1)/$(2).EXE: build/$(1)/$(2)/main.obj build/$(1)/$(2)/setup.obj \
                   $$(patsubst %.c,build/$(1)/%.obj,$$(filter-out src/%,$$($(2)_SRCS))) $(4)
	$$(call link_$(1),$$@,$(2),$$($(2)_DESC),$$(filter-out %/win2_crt.obj %/win2_ahshift.obj,$$(filter %.obj,$$^)))
endef

# ── Windows 3.0 real mode (bin/wr) ───────────────────────────────────────────
# The Windows programs again, for win /r: 8086 code (-0: real mode is what
# Windows 3.0 runs in on an 8088 or 8086), GEMU_REALMODE defined, and not
# marked protected mode only (no wrc -t).  The same objects' flags as
# Windows' (above): build/wr/X.obj gets what build/X.obj does.
WR_FLAGS := $(subst -2 ,-0 ,$(CFLAGS)) -bt=windows -zWs -dGEMU_REALMODE -dGEMU_LITE
# GEMU Lite (core/src/lite.c): in 640 KB, without the monitor's commands and
# window, save states, screenshots, drives and the ROM database - these
# left out, lite.c's stand-ins in their place.
LITE_OUT := core/src/monitor_dev.c core/src/monitor_symbols.c core/src/monitor_win16.c \
            core/src/screendump.c core/src/drive.c hardware/romdb.c core/src/sha256.c
WR_SHARED_SRCS := $(filter-out $(LITE_OUT),$(SHARED_SRCS)) core/src/lite.c core/src/rm_alloc.c
wr = $(patsubst build/%,build/wr/%,$(1))
$(call wr,$(MON_OBJS) $(RCA_MACHINE_OBJS) $(MOS_MACHINE_OBJS)): WR_FLAGS += -zc -zt=32
$(call wr,$(CORE_ZC_OBJS)): WR_FLAGS += -zc
$(call wr,$(NES_SRCS:%.c=build/%.obj)): WR_FLAGS += -op
$(call wr,build/vga/mos/rp2c02.obj build/audio/apu2a03.obj build/hardware/machine/mos/machine_nes.obj): WR_FLAGS += -oe=40
# (not the 6502's, as in the other builds: in real mode its 11 KB more of
# code to keep in memory cost more than the inlining gained)
# the programs (above), not the cores: see link_wr
WR_CORES := $(REAL_PROGRAMS:%=bin/wr/%.EXE)
realmode: bin/wr/GEMU.EXE $(WR_CORES)

build/wr/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(WR_FLAGS) $(REAL_SEG) -fo=$@ $<
build/wr/src/main_%.obj: src/main.c src/machines.inc $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(WR_FLAGS) $(REAL_SEG) -dHAVE_$(shell echo $* | tr a-z A-Z) -fo=$@ $<
build/wr/src/launcher.obj: src/machines.inc
build/wr/gemu16.lib: $(WR_SHARED_SRCS:%.c=build/wr/%.obj)
	rm -f $@
	printf '+%s\n' $^ > build/wr/gemu16.lbc
	$(OWBIN)/wlib -q -n $@ @build/wr/gemu16.lbc
# link_wr(EXE, module name, description, objects): link's, without -t, and
# the code moveable and discardable (REAL_SEG), loaded only when called:
# Windows keeps what runs, as there's room, in 640 KB with the data.  Far
# calls and far pointers to the code are by the entry table (Windows
# updates it), -zc's strings and tables stay where they are (fixed).  The
# C library's code is fixed: its far pointers (its exit list ...) to it.
# core/src/rm_alloc.c's malloc, calloc, realloc and free replace the C
# library's (wlink's W1027, "redefinition ignored", says so: not shown).
# Still no cores (GCMOS is 520 KB of code), but programs, a machine or a few.
define link_wr
	@mkdir -p bin/wr
	{ echo "system windows"; echo "name $(1)"; \
	  echo "option quiet, map=build/wr/$(2).map, modname=$(2)"; \
	  echo "option description '$(3)'"; \
	  echo "option stack=16384, heapsize=4096"; echo "disable 1027"; \
	  echo "segment class 'CODE' moveable discardable loadoncall"; \
	  echo "segment _TEXT fixed preload"; \
	  $(foreach s,$($(2)_FIXED),echo "segment $(s) fixed preload";) \
	  printf 'file %s\n' $(4); \
	  echo "library build/wr/gemu16.lib"; } > build/wr/$(2).lnk
	$(OWBIN)/wlink @build/wr/$(2).lnk
	$(OWBIN)/wrc -q -bt=windows -s0 -30 build/gemu16.res $(1)
endef
bin/wr/GEMU.EXE: build/wr/src/launcher.obj build/wr/gemu16.lib build/gemu16.res
	$(call link_wr,$@,GEMU,GEMU - Generic EMUlator,build/wr/src/launcher.obj)
$(foreach p,$(REAL_PROGRAMS),$(eval $(call real_program,wr,$(p),WR_FLAGS,build/wr/gemu16.lib build/gemu16.res)))
install-realmode: realmode
	mkdir -p $(WRDESTDIR)
	cp bin/wr/GEMU.EXE $(WR_CORES) tests/data/chip8/DEMO.8O tests/data/chip8/BEEP.8O \
	   tests/data/rca/VIPDEMO.BIN $(WRDESTDIR)/

# ── Windows 2 (bin/w2) ───────────────────────────────────────────────────────
# Windows 2.x (and Windows/386 2.x, which runs Windows programs in real mode
# too): the real-mode programs again, GEMU_WIN2 defined as well, for what
# Windows 2 hasn't got (no DIBs or palettes, ChangeMenu for menus, LoadModule
# for WinExec ...).  Linked as wlink's "windows2" (expects Windows 2.0, so
# 2.x loads it), with:
# - -fpc: floating point by library calls, not the 8087 emulator, WIN87EM.DLL,
#   which came with Windows 3.0;
# - core/src/win2_crt.obj: what the C library imports from Windows 3.0;
# - core/src/ini_dos.c: GEMU.INI read and written by GEMU, beside the program
#   (Windows 2 has only WIN.INI's GetProfileString);
# - no resources: Windows 2's icons aren't 3.0's, the only resource there is.
W2_FLAGS := $(subst -2 ,-0 ,$(CFLAGS)) -bt=windows -zWs -dGEMU_REALMODE -dGEMU_LITE -dGEMU_WIN2 -fpc
w2 = $(patsubst build/%,build/w2/%,$(1))
$(call w2,$(MON_OBJS) $(RCA_MACHINE_OBJS) $(MOS_MACHINE_OBJS)): W2_FLAGS += -zc -zt=32
$(call w2,$(CORE_ZC_OBJS)): W2_FLAGS += -zc
$(call w2,$(NES_SRCS:%.c=build/%.obj)): W2_FLAGS += -op
$(call w2,build/vga/mos/rp2c02.obj build/audio/apu2a03.obj build/hardware/machine/mos/machine_nes.obj): W2_FLAGS += -oe=40
W2_CORES := $(REAL_PROGRAMS:%=bin/w2/%.EXE)
W2_SHARED_SRCS := $(WR_SHARED_SRCS) core/src/ini_dos.c
win2: bin/w2/GEMU.EXE $(W2_CORES)

build/w2/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(W2_FLAGS) $(REAL_SEG) -fo=$@ $<
build/w2/src/main_%.obj: src/main.c src/machines.inc $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(W2_FLAGS) $(REAL_SEG) -dHAVE_$(shell echo $* | tr a-z A-Z) -fo=$@ $<
build/w2/src/launcher.obj: src/machines.inc
build/w2/gemu16.lib: $(W2_SHARED_SRCS:%.c=build/w2/%.obj)
	rm -f $@
	printf '+%s\n' $^ > build/w2/gemu16.lbc
	$(OWBIN)/wlib -q -n $@ @build/w2/gemu16.lbc
# link_w2(EXE, module name, description, objects): link_wr's, for Windows 2
define link_w2
	@mkdir -p bin/w2
	{ echo "system windows2"; echo "name $(1)"; \
	  echo "option quiet, map=build/w2/$(2).map, modname=$(2)"; \
	  echo "option description '$(3)'"; \
	  echo "option stack=16384, heapsize=4096"; echo "disable 1027"; \
	  echo "segment class 'CODE' moveable discardable loadoncall"; \
	  echo "segment _TEXT fixed preload"; \
	  $(foreach s,$($(2)_FIXED),echo "segment $(s) fixed preload";) \
	  printf 'file %s\n' build/w2/core/src/win2_crt.obj build/w2/core/src/win2_ahshift.obj $(4); \
	  echo "library build/w2/gemu16.lib"; } > build/w2/$(2).lnk
	$(OWBIN)/wlink @build/w2/$(2).lnk
endef
# __AHSHIFT of the program's own (core/src/win2_ahshift.asm): Windows 1.0x's
# KERNEL hasn't got it, and with it there the Windows 2 programs run on
# Windows 1.0x too
build/w2/core/src/win2_ahshift.obj: core/src/win2_ahshift.asm
	@mkdir -p $(dir $@)
	$(OWBIN)/wasm -q -fo=$@ $<
bin/w2/GEMU.EXE: build/w2/src/launcher.obj build/w2/core/src/win2_crt.obj build/w2/core/src/win2_ahshift.obj build/w2/gemu16.lib
	$(call link_w2,$@,GEMU,GEMU - Generic EMUlator,build/w2/src/launcher.obj)
$(foreach p,$(REAL_PROGRAMS),$(eval $(call real_program,w2,$(p),W2_FLAGS,build/w2/core/src/win2_crt.obj build/w2/core/src/win2_ahshift.obj build/w2/gemu16.lib)))

# ── MS-DOS (bin/dos) ─────────────────────────────────────────────────────────
# The same programs, the same sources but for the platform's (core/src/*_dos.c
# for *_win16.c; GEMU_DOS defined):
#   GEMU.EXE, GCCHIP8.EXE, GCRCA.EXE   16-bit, real mode, large model: any PC
#                                      with a VGA (-0: an 8086 will do)
#   GCMOS.EXE                          32-bit (more than 640 KB: DOS/32A, and
#                                      DOS32A.EXE beside it), a 386; its
#                                      front (src/stub386.c, 8086) says so on less
DOS16_FLAGS := -zq -ml -0 -za99 -wx -we -wcd=303 -ox $(INCS) -bt=dos -dGEMU_DOS
DOS32_FLAGS := -zq -mf -3r -za99 -wx -we -wcd=303 -ox $(INCS) -bt=dos -dGEMU_DOS \
               -fi=core/include/gemu/flat.h
DOS_PLATFORM := core/src/dos_hw.c core/src/dos_text.c core/src/dos_menu.c core/src/dos_gfx.c core/src/gemu_display_dos.c \
                core/src/audio_out_dos.c core/src/tone_out_dos.c core/src/console_dos.c \
                core/src/monitor_dos.c core/src/util_dos.c core/src/ini_dos.c
WIN_PLATFORM := core/src/audio_out_win16.c core/src/console_win16.c core/src/terminal_win16.c core/src/gemu_display_win16.c \
                core/src/gemu_menubar_win16.c core/src/input_dialog_win16.c core/src/list_dialog_win16.c \
                core/src/monitor_win16.c core/src/tone_out_win16.c core/src/util.c core/src/video_win16.c \
                core/src/win16_dll.c
DOS_SHARED_SRCS := $(filter-out $(WIN_PLATFORM),$(SHARED_SRCS)) $(DOS_PLATFORM)
DOS_CORES := bin/dos/GCCHIP8.EXE bin/dos/GCRCA.EXE bin/dos/GCMOS.EXE

dos: bin/dos/GEMU.EXE $(DOS_CORES) bin/dos/DOS32A.EXE

build/d16/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc $(DOS16_FLAGS) -fo=$@ $<
build/d32/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc386 $(DOS32_FLAGS) -fo=$@ $<
build/d16/src/main_%.obj: src/main.c src/machines.inc $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc $(DOS16_FLAGS) -dHAVE_$(shell echo $* | tr a-z A-Z) -fo=$@ $<
build/d32/src/main_%.obj: src/main.c src/machines.inc $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc386 $(DOS32_FLAGS) -dHAVE_$(shell echo $* | tr a-z A-Z) -fo=$@ $<
build/d16/src/launcher.obj: src/machines.inc
# 16-bit: as Windows' (above), the big tables and buffers out of DGROUP
D16_FAR_OBJS := $(patsubst build/%,build/d16/%,$(MON_OBJS) $(CORE_ZC_OBJS) $(RCA_MACHINE_OBJS)) \
                $(patsubst %.c,build/d16/%.obj,$(DOS_PLATFORM) core/src/monitor_dos.c)
$(D16_FAR_OBJS): DOS16_FLAGS += -zc -zt=32

build/d16/gemu16.lib: $(DOS_SHARED_SRCS:%.c=build/d16/%.obj)
	rm -f $@
	printf '+%s\n' $^ > build/d16/gemu16.lbc
	$(OWBIN)/wlib -q -n $@ @build/d16/gemu16.lbc
build/d32/gemu16.lib: $(DOS_SHARED_SRCS:%.c=build/d32/%.obj)
	rm -f $@
	printf '+%s\n' $^ > build/d32/gemu16.lbc
	$(OWBIN)/wlib -q -n $@ @build/d32/gemu16.lbc

# link16(EXE, name, objects): a real-mode DOS program
define link16
	@mkdir -p bin/dos
	{ echo "system dos"; echo "name $(1)"; \
	  echo "option quiet, map=build/d16/$(2).map, stack=16384"; \
	  printf 'file %s\n' $(3); \
	  echo "library build/d16/gemu16.lib"; } > build/d16/$(2).lnk
	$(OWBIN)/wlink @build/d16/$(2).lnk
endef

bin/dos/GEMU.EXE: build/d16/src/launcher.obj build/d16/gemu16.lib
	$(call link16,$@,GEMU,build/d16/src/launcher.obj)
bin/dos/GCCHIP8.EXE: build/d16/src/main_chip8.obj $(CHIP8_FAM_SRCS:%.c=build/d16/%.obj) build/d16/gemu16.lib
	$(call link16,$@,GCCHIP8,$(filter %.obj,$^))
bin/dos/GCRCA.EXE: build/d16/src/main_rca.obj $(RCA_FAM_SRCS:%.c=build/d16/%.obj) build/d16/gemu16.lib
	$(call link16,$@,GCRCA,$(filter %.obj,$^))

# The 386 core's 8086 front: small model
build/d16/STUB386.EXE: src/stub386.c Makefile
	@mkdir -p build/d16
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc -zq -ms -0 -za99 -wx -we -os -bt=dos -fo=build/d16/stub386.obj $<
	$(OWBIN)/wlink op q sys dos name $@ op stack=2048 file build/d16/stub386.obj

bin/dos/GCMOS.EXE: build/d32/src/main_mos.obj $(MOS_FAM_SRCS:%.c=build/d32/%.obj) build/d32/gemu16.lib \
                   build/d16/STUB386.EXE
	@mkdir -p bin/dos
	{ echo "format os2 le"; echo "name $@"; \
	  echo "option quiet, map=build/d32/GCMOS.map, stack=65536"; \
	  echo "option osname='DOS/32 Advanced DOS Extender (LE-style)', stub=build/d16/STUB386.EXE"; \
	  echo "libpath $(WATCOM)/lib386/dos"; echo "libpath $(WATCOM)/lib386"; \
	  printf 'file %s\n' $(filter %.obj,$^); \
	  echo "library build/d32/gemu16.lib"; } > build/d32/GCMOS.lnk
	$(OWBIN)/wlink @build/d32/GCMOS.lnk

bin/dos/DOS32A.EXE: $(WATCOM)/binw/dos32a.exe
	@mkdir -p bin/dos
	cp $< $@

clean:
	rm -rf build bin
