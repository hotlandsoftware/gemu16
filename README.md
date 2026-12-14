# GEMU16
Base [GEMU](https://github.com/hotlandsoftware/gemu) source code for 16-bit machines. 

## Building
### Windows 3.1 Target
#### Linux
On Linux, with [Open Watcom v2](https://github.com/open-watcom/open-watcom-v2)
in `/opt/watcom` (Arch: `yay -S openwatcom-v2`; elsewhere, set `WATCOM`):
```
make            # bin/GEMU.EXE
make check      # the CHIP-8 tests, 16-bit, in DOSBox-X
make install    # to ~/dosbox-x/GEMU16 (C:\GEMU16 there); DESTDIR=... for elsewhere
```

## Supported Targets
- Windows 3.1