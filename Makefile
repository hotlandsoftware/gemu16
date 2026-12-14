# GEMU16: builds bin/GEMU.EXE, a 16-bit Windows 3.1 program, on Linux with
# Open Watcom v2 (AUR: openwatcom-v2).
#
#   make                the emulator
#   make check          the CHIP-8 tests, 16-bit, in DOSBox-X
#   make install        copies it and the demo to $(DESTDIR) (default:
#                       ~/dosbox-x/GEMU16, C:\GEMU16 in win31.conf)

WATCOM  ?= /opt/watcom
OWBIN   := $(WATCOM)/binl64
export WATCOM
export PATH := $(OWBIN):$(PATH)
DESTDIR ?= $(HOME)/dosbox-x/GEMU16
DOSBOX  ?= dosbox-x

WINC := $(WATCOM)/h;$(WATCOM)/h/win
INCS := -i=core/include -i=core/src -i=cpu/chip8
# -ml: far code and data; -2: any CPU Windows 3.1 runs on; -zWs: Windows
# prologues, callbacks finding their data segment through SS
CFLAGS := -zq -ml -2 -za99 -wx -we -wcd=303 -ox $(INCS)
WINFLAGS := $(CFLAGS) -bt=windows -zWs
DOSFLAGS := $(CFLAGS) -bt=dos

SRCS := src/main.c src/chip8_setup.c \
        cpu/chip8/chip8_cpu.c cpu/chip8/chip8_dev.c cpu/chip8/octo.c \
        hardware/machine/chip8/machine_chip8.c \
        core/src/args.c core/src/console_win16.c core/src/gemu_display.c \
        core/src/gemu_display_menu.c core/src/gemu_display_win16.c \
        core/src/gemu_menubar_win16.c core/src/input_dialog_win16.c \
        core/src/memory.c core/src/menu.c \
        core/src/tcg.c core/src/tone_out_win16.c core/src/util.c core/src/video_win16.c core/src/win16_keys.c
OBJS := $(SRCS:%.c=build/%.obj)
HDRS := $(shell find core cpu -name '*.h')

TEST_SRCS := tests/chip8_core.c cpu/chip8/chip8_cpu.c cpu/chip8/chip8_dev.c \
             cpu/chip8/octo.c core/src/memory.c core/src/tcg.c
TEST_OBJS := $(TEST_SRCS:%.c=build/dos/%.obj)

.PHONY: all check install clean
.DELETE_ON_ERROR:
all: bin/GEMU.EXE

build/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wcc $(WINFLAGS) -fo=$@ $<

build/dos/%.obj: %.c $(HDRS) Makefile
	@mkdir -p $(dir $@)
	INCLUDE='$(WATCOM)/h' $(OWBIN)/wcc $(DOSFLAGS) -fo=$@ $<
build/dos/tests/chip8_core.obj: hardware/machine/chip8/machine_chip8.c

build/gemu16.res: packaging/windows/gemu16.rc packaging/windows/gemu.ico
	@mkdir -p build
	cd packaging/windows && INCLUDE='$(subst ;,:,$(WINC))' $(OWBIN)/wrc -q -r -bt=windows -fo=$(CURDIR)/$@ gemu16.rc

bin/GEMU.EXE: $(OBJS) build/gemu16.res
	@mkdir -p bin
	{ echo "system windows"; echo "name $@"; \
	  echo "option quiet, map=build/gemu16.map, modname=GEMU"; \
	  echo "option description 'GEMU - Generic EMUlator'"; \
	  echo "option stack=16384, heapsize=4096"; \
	  printf 'file %s\n' $(OBJS); \
	  echo "library mmsystem, commdlg"; } > build/gemu16.lnk
	$(OWBIN)/wlink @build/gemu16.lnk
	$(OWBIN)/wrc -q -bt=windows build/gemu16.res $@

build/dos/C8TEST.EXE: $(TEST_OBJS)
	$(OWBIN)/wlink op q sys dos name $@ op stack=8192 $(patsubst %,file %,$(TEST_OBJS))

check: build/dos/C8TEST.EXE
	tests/run_dos.sh $(DOSBOX) build/dos/C8TEST.EXE

install: all
	mkdir -p $(DESTDIR)
	cp bin/GEMU.EXE tests/data/chip8/DEMO.8O tests/data/chip8/BEEP.8O $(DESTDIR)/

clean:
	rm -rf build bin
