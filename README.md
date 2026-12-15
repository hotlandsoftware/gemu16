# GEMU16
Base [GEMU](https://github.com/hotlandsoftware/gemu) source code for 16-bit machines. 

## Building
### Windows 3.1 Target
#### Linux
On Linux, with [Open Watcom v2](https://github.com/open-watcom/open-watcom-v2)
in `/opt/watcom` (Arch: `yay -S openwatcom-v2`; elsewhere, set `WATCOM`):
```
make            # bin/GEMU.EXE
make check      # the tests, 16-bit, in DOSBox-X
make install    # to ~/dosbox-x/GEMU16 (C:\GEMU16 there); DESTDIR=... for elsewhere
```

## Machines
- `chip8`: generic CHIP-8 interpreter. `GEMU -M chip8 -rom DEMO.8O`
- `vip`: RCA COSMAC VIP (1977), with the VP-590's colour as `-vga cdp1869`.
  `GEMU -M vip -device vip-keypad -rom VIPDEMO.BIN`

`GEMU -M <machine> -h` lists a machine's options.

## Monitor
GEMU's monitor, in a window: Ctrl+Alt+2 opens it, `help` lists the commands
(`info`, `x`, `break`, `step`, `savevm`, `screendump`, `wavcapture`,
`device_add`, ...). Up and Down recall earlier lines. A breakpoint brings it up.
- `-monitor vc` (or `stdio`) opens it at start; `-monitor none` turns it off
- `-S` starts paused; `cont` goes on
- `-no-shutdown`: `quit` pauses instead of ending

There's no VNC or network here, so their commands answer as GEMU's do without
`-vnc` or `-nic`.

## Supported Targets
- Windows 3.1