/*
 * codeseg.h - the real-mode builds' code, moveable (the Makefile's -fi=, with
 * -nt=MODULE_STR and GEMU_CODESEG "MODULE_CODE").  Real mode has 640 KB for
 * code and data alike: there Windows loads a moveable, discardable code
 * segment when it is called, and throws it away when it needs the room.
 *
 * A module's functions go into MODULE_CODE, moveable and discardable (the
 * link's "segment"s): far calls and far pointers to them are by the
 * program's entry table, whose entries Windows keeps pointing at them.
 * What -zc puts in the code - strings, constant tables, whose far pointers
 * are kept in data - stays in the module's other code segment, MODULE_STR
 * (-nt), fixed: nothing would update those pointers if it moved.
 *
 * And every function's frame as Windows' own (loadds): inc bp, push bp,
 * mov bp,sp, push ds.  To throw away a segment a function in it is still
 * running in (it called something that needed the room), real-mode Windows
 * walks the stack's frames and points their return addresses at a stub
 * that loads the segment again - and gives back DS from [bp-2].  Watcom's
 * frame has some other register there: the function went on with that as
 * its DS, and Windows hung or stopped (FatalExit 0x00FF).
 */
#pragma code_seg(GEMU_CODESEG, "CODE")
#pragma aux default loadds
