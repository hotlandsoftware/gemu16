# GEMU16
Base [GEMU](https://github.com/hotlandsoftware/gemu) source code for 16-bit machines. 

## Building
### Windows 3.1 Target
#### Linux
On Linux, with [Open Watcom v2](https://github.com/open-watcom/open-watcom-v2)
in `/opt/watcom` (Arch: `yay -S openwatcom-v2`; elsewhere, set `WATCOM`):
```
make            # bin/GEMU.EXE
make check      # the tests, 16-bit, in DOSBox-X (some in Windows 3.1 there:
                # WIN31=..., the directory with its WINDOWS, ~/dosbox-x by default)
make install    # to ~/dosbox-x/GEMU16 (C:\GEMU16 there); DESTDIR=... for elsewhere
```

## Machines
- `chip8`: generic CHIP-8 interpreter. `GEMU -M chip8 -rom DEMO.8O`
- `vip`: RCA COSMAC VIP (1977), with the VP-590's colour as `-vga cdp1869`.
  `GEMU -M vip -device vip-keypad -rom VIPDEMO.BIN`
- `studio2`: RCA Studio II (1977), and its clones `apollo80`, `cm1200`,
  `mpt02`, `mpt02j`, `mtc9016`, `sm1200` and `visicom`.
  `GEMU -M studio2 -rom C:\ROMS\STUDIO2 -cartridge GAME.ST2`
- `pecom32`: Pecom 32 (1985), and `pecom64`. `GEMU -M pecom64 -rom C:\ROMS\PECOM64`
- `destroyer`: Cidelsa Destroyer (1981), and `altair2`. `GEMU -M destroyer -rom C:\ROMS\DESTRYER`
- `rca`: GEMU's generic COSMAC machine, not yet implemented there either.
- `apple1`: Apple I (1976), 8K of RAM by default (`-m 1K` to `-m 52K`). With no ROM it
  runs GEMU's own small monitor; `-rom 0xFF00:WOZMON.ROM` runs the Woz monitor.
  `-tape FILE` (or `-tape ADDR:FILE`) loads a program into RAM, at $0280 if no
  address is given. `GEMU -M apple1`
- `kim1`: MOS KIM-1 (1976): the panel's LEDs and keypad in the window, its TTY
  as `-device vt100` (a second window), and `-device wozmon`. `-tape FILE` is
  the cassette for the monitor's SAVE and LOAD: binary, or WAV (.WAV).
  `GEMU -M kim1 -rom C:\ROMS\KIM1`
- `magicfly`: Magic Fly, and `7mezzo` (7 e Mezzo): one 6502, a 1-bit DAC
  (`-soundhw none` to silence it), DIP switches as `-M magicfly,dsw=0x7F`.
  `GEMU -M magicfly -rom C:\ROMS\MAGICFLY`
- `5clown`: IGS Five Clown (1993): two 6502s, the OKI MSM6295's samples (with
  its ROM), DIP switches as `-M 5clown,dip2=0xC7` (`dip1` to `dip4`). The
  AY-3-8910 is a stub, as in GEMU. `GEMU -M 5clown -rom C:\ROMS\5CLOWN`
- `atari2600`: Atari 2600 (1977), and `atari2600pal` and `atari2600secam`.
  `-cartridge FILE` is the game (.BIN or .A26; its bank switching found from
  its contents, or named by its extension: .F8, .E0, .3F, ...). Controllers
  as `-device cx40` (the default), `cx10` or `cx30` (paddles), one per jack;
  the console's switches as keys, or `-M atari2600,-color,left_difficulty=a`.
  View shows the TV picture or the full frame (Ctrl+Alt+1, Ctrl+Alt+2: the
  monitor is Ctrl+Alt+3 here, the console after them, as in QEMU); Debug
  reloads the cartridge or colours the TIA's objects. The monitor adds `tia`,
  `riot`, `disas`, `frame`, `scanline`, `breakline`, `trace` and more.
  `GEMU -M atari2600 -cartridge PITFALL.BIN`
- `mos`: GEMU's generic 6502 machine: RAM, ROM, a timer and a serial port
  (`-device vt100`). `GEMU -M mos -rom 0xF000:TEST.ROM`

Arcade machines keep their NVRAM beside GEMU.EXE (MAGICFLY.NVR, 7MEZZO.NVR,
5CLOWN.NVR).

`-rom DIR` finds a machine's ROMs in a directory by their contents (names don't
matter; no zip files); with no ROMs, GEMU lists the ones it knows. `-mode pal`
or `-mode ntsc` sets the TV standard. `GEMU -M <machine> -h` lists a machine's
options.

## Monitor
GEMU's monitor, in a window: Ctrl+Alt+2 opens it (Ctrl+Alt+3 on the Atari
2600), `help` lists the commands (`info`, `x`, `break`, `step`, `savevm`,
`screendump`, `wavcapture`, `device_add`, ...). Up and Down recall earlier lines. A breakpoint brings it up.
- `-monitor vc` (or `stdio`) opens it at start; `-monitor none` turns it off
- `-S` starts paused; `cont` goes on
- `-no-shutdown`: `quit` pauses instead of ending

There's no VNC or network here, so their commands answer as GEMU's do without
`-vnc` or `-nic`.

## Supported Targets
- Windows 3.1