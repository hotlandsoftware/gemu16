#pragma once
/*
 * (GEMU16) The 32-bit DOS core's (GCMOS.EXE, under DOS/32A): forced into
 * every file it's built from (-fi), ahead of the file's own includes.
 *
 * Memory there is flat - one segment, 32-bit pointers - so what the 16-bit
 * programs do for memory past 64 KB is nothing: a huge pointer is a plain
 * one, halloc() calloc(), and a block never crosses a segment, which the
 * code finds with FP_OFF(): its offset in its segment is 0 here, as a
 * block's start is in real mode, and "the room left in this segment" from
 * it is always a whole 64 KB.
 */
#ifdef __386__
#include <dos.h>
#include <i86.h>
#include <malloc.h>
#include <stdlib.h>

#define __huge
#undef  FP_OFF
#define FP_OFF(p) 0u
#define halloc(n, size) calloc((size_t)(n), (size_t)(size))
#define hfree(p) free(p)
#endif
