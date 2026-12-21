; win2_ahshift.asm - (GEMU16 Windows 2 build) __AHSHIFT, the shift that
; makes a huge pointer's selector step for each 64 KB: 12 in real mode,
; which is all Windows 1.0x and 2.x run programs in.  Windows 2's KERNEL
; exports it (ordinal 113), Windows 1.0x's hasn't got it, and a program
; that imports something its Windows lacks never starts there: the C
; library's huge-pointer code and GEMU's take it from here instead.
.model large
public __AHSHIFT
__AHSHIFT equ 12
end
