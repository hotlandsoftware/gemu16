# GEMU16
Base [GEMU](https://github.com/hotlandsoftware/gemu) source code for 16-bit operating systems and machines. Does not require Win32s.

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

This should work on all variants of Windows 3.1, Windows 3.0 untested