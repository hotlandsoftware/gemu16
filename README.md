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

## Supported Targets
- Windows 3.1