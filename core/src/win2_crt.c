/*
 * win2_crt.c - (GEMU16, Windows 2 build only) what Watcom's C library takes
 * from Windows 3.0 and Windows 2 doesn't have.
 *
 * The library's startup finds the environment with GetDOSEnvironment() and
 * looks for an 8087 with GetWinFlags(), and its multibyte setup asks the
 * keyboard driver for the code page and KERNEL for DBCS lead bytes.
 * Windows 2.11's KERNEL and KEYBOARD export none of these, and Windows 2
 * won't load a program that imports one.  This file is linked as an object,
 * before the import libraries, so the library's calls come here instead.
 */
#include <windows.h>
#include <dos.h>

/* The environment: the segment at offset 2Ch of the program's PSP */
LPSTR WINAPI GetDOSEnvironment(void) {
    UINT psp = GetCurrentPDB();
    UINT env = *(UINT FAR *)MK_FP(psp, 0x2C);
    return (LPSTR)MK_FP(env, 0);
}

/* Real mode, no 8087: GEMU16's Windows 2 build does floating point in
 * software (-fpc), and runs on any PC Windows 2 does */
DWORD WINAPI GetWinFlags(void) { return 0; }

/* (single-byte: Windows 2 only ever was, outside Japan, Korea and China) */
int WINAPI GetKBCodePage(void) { return 437; }

BOOL WINAPI IsDBCSLeadByte(BYTE c) {
    (void)c;
    return FALSE;
}
