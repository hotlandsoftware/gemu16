# GEMU16
Base [GEMU](https://github.com/hotlandsoftware/gemu) source code for 16-bit operating systems and machines. Does not require Win32s.

## Building
### Windows 3.1 Target
#### Linux
On Linux, with [Open Watcom v2](https://github.com/open-watcom/open-watcom-v2)
in `/opt/watcom` (Arch: `yay -S openwatcom-v2`; elsewhere, set `WATCOM`):
```
make            # bin/GEMU.EXE (the launcher) and the cores: GCCHIP8.EXE, GCRCA.EXE, GCMOS.EXE
make check      # the tests, 16-bit, in DOSBox-X (some in Windows 3.1 there:
                # WIN31=..., the directory with its WINDOWS, ~/dosbox-x by default)
make install    # to ~/dosbox-x/GEMU16 (C:\GEMU16 there); DESTDIR=... for elsewhere
```

As in GEMU, each family of machines is its own program, a *core*: GCMOS.EXE
(NES, Atari, KIM-1 ...), GCRCA.EXE (COSMAC VIP, Studio II ...), GCCHIP8.EXE.
GEMU.EXE is the launcher: `GEMU -M nes ...` starts GCMOS.EXE with the same
command line, and `GEMU -M ?` lists the machines of the cores it finds, beside
it and then on PATH.  A core can be left out, or installed on its own; it also
runs by itself, with the same command line.

This should work on all variants of Windows 3.1, and on Windows 3.0 in standard
or 386 enhanced mode.  Windows 3.0 without Multimedia Extensions has no
MMSYSTEM.DLL or COMMDLG.DLL: there, the beeper machines (CHIP-8 and the
like) sound through the PC speaker, the others are silent, and a list of
files stands in for the Open dialog.