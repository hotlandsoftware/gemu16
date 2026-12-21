/*
 * rm_alloc.c - (GEMU16 real mode) malloc, calloc, realloc and free in
 * place of the C library's.
 *
 * Two things the C library's own heap gets wrong in real-mode Windows,
 * with the code moveable and discardable (see gemu/codeseg.h):
 *
 * - It grows by moveable segments that it locks.  Windows places a moveable
 *   block high, among the discardable code, and a locked one can't move
 *   again: each splits the free memory around it, so a 61 KB block took
 *   77 KB of the largest free one, and the NES didn't fit.  A fixed block
 *   (GMEM_FIXED) Windows places low, moving what's moveable out of its way.
 *
 * - Its functions keep the frame Windows needs (inc bp, push bp, mov bp,sp)
 *   but not the caller's DS at [bp-2].  When Windows discards or moves the
 *   code a C library function (strdup, fopen, fread...) is to return to, it
 *   restores DS from there, so an allocation inside one that makes room by
 *   discarding code crashes the program later (FatalExit 0x00FF).
 *
 * So the C library's heap grows by fixed segments (__win_alloc_flags);
 * blocks of BIG_BLOCK bytes and more are fixed blocks of their own; and
 * room is made (compacting, discarding) only when the call came from GEMU's
 * code, not the C library's - all of which is in _TEXT, here too.  (The C
 * library's frames inside malloc then return to fixed code: harmless.)
 * The flags are left at no room, for the C library's own calls of _fmalloc
 * (strdup's, fopen's...).  A fixed block starts at offset 0 of its segment, which a heap
 * block never does (the heap's header is there): that tells free which it
 * is.  gemu_huge_alloc (memory.c) makes its blocks the same way.
 */
#include <windows.h>
#include <dos.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* Not from <stdlib.h> and <malloc.h>: their declarations of malloc and
 * the rest would give these functions the C library's calling convention,
 * not codeseg.h's (loadds), whose frame keeps the caller's DS at [bp-2] -
 * and Windows needs it there most when malloc makes room. */
void __far *_fmalloc(size_t n);
void __far *_frealloc(void __far *p, size_t n);
void _ffree(void __far *p);
size_t _fmsize(void __far *p);
extern unsigned long __win_alloc_flags, __win_realloc_flags;

/* the allocator itself, with the C library, in fixed code */
#pragma code_seg("_TEXT", "CODE")

#define BIG_BLOCK 4096u
#define NO_ROOM   (GMEM_NOCOMPACT | GMEM_NODISCARD)

/* The code segment a function (with the frame codeseg.h gives every
 * function: inc bp, push bp, mov bp,sp) returns to, and this one's */
unsigned return_cs(void);
#pragma aux return_cs = "mov ax, word ptr [bp+4]" value [ax];
unsigned this_cs(void);
#pragma aux this_cs = "mov ax, cs" value [ax];

/* How the C library's heap grows for this call: fixed segments, and
 * making room only if the call came from GEMU's code (the C library's
 * frames inside it return to fixed code, here, which never moves) */
static void heap_flags(bool make_room) {
    __win_alloc_flags = GMEM_FIXED | (make_room ? 0 : NO_ROOM);
    __win_realloc_flags = make_room ? 0 : NO_ROOM;   /* in place, or not at all */
}

static void *fixed_alloc(unsigned long size, bool make_room) {
    HGLOBAL h = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT | (make_room ? 0 : NO_ROOM),
                            size ? size : 1uL);
    return h ? GlobalLock(h) : NULL;
}

static HGLOBAL fixed_handle(void *p) {
    return (HGLOBAL)LOWORD(GlobalHandle(FP_SEG(p)));
}

static void fixed_free(void *p) {
    HGLOBAL h = fixed_handle(p);
    if (h) {
        GlobalUnlock(h);
        GlobalFree(h);
    }
}

static void *alloc(size_t n, bool make_room) {
    if (n >= BIG_BLOCK) return fixed_alloc(n, make_room);
    heap_flags(make_room);
    void *p = _fmalloc(n);
    heap_flags(false);   /* for the C library's own calls of _fmalloc */
    return p;
}

static void release(void *p) {
    if (!p) return;
    if (FP_OFF(p) == 0) fixed_free(p);
    else _ffree(p);
}

void __huge *gemu_rm_huge_alloc(unsigned long size) {
    return (void __huge *)fixed_alloc(size, true);
}

void gemu_rm_huge_free(void __huge *p) {
    if (p) fixed_free((void *)p);
}

void *malloc(size_t n) {
    return alloc(n, return_cs() != this_cs());
}

void *calloc(size_t n, size_t size) {
    unsigned long total = (unsigned long)n * size;
    if (total > 0xFFF0uL) return NULL;
    void *p = alloc((size_t)total, return_cs() != this_cs());
    if (p && total < BIG_BLOCK) _fmemset(p, 0, (size_t)total);   /* (fixed ones are) */
    return p;
}

void free(void *p) {
    release(p);
}

void *realloc(void *p, size_t n) {
    bool make_room = return_cs() != this_cs();
    if (!p) return alloc(n, make_room);
    if (!n) { release(p); return NULL; }
    bool fixed = FP_OFF(p) == 0;
    if (!fixed && n < BIG_BLOCK) {
        heap_flags(make_room);
        void *q = _frealloc(p, n);
        heap_flags(false);
        if (q) return q;
    }
    size_t had = fixed ? (size_t)GlobalSize(fixed_handle(p)) : _fmsize(p);
    void *q = alloc(n, make_room);
    if (!q) return NULL;
    _fmemcpy(q, p, had < n ? had : n);
    release(p);
    return q;
}
