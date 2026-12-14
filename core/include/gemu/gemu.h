#pragma once

#define GEMU_VERSION_MAJOR 0
#define GEMU_VERSION_MINOR 0
#define GEMU_VERSION_PATCH 2
/* GEMU's version this port follows (core/include/gemu/gemu.h there). */
#define GEMU_VERSION_STAGE "A"
#define GEMU_VERSION_STR   "0.0.2 A"

#define GEMU_UNUSED(x) ((void)(x))

#define GEMU_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/*
 * GEMU16 house rules, for code coming over from GEMU:
 *   - int, unsigned and size_t are 16 bits: anything that can pass 32767
 *     (addresses, colours, action bits, counts, products) is uint32_t/long,
 *     and its constants and shifts say UL (1UL << n).
 *   - one malloc/calloc or static object is at most 64 KB.
 *   - 64-bit arithmetic is a library call: keep it out of run loops.
 *   - Open Watcom's C99 has no compound literals; designated initialisers
 *     take constants only.
 *   - Windows 3.1 multitasks cooperatively: a loop that waits must go
 *     through gemu_sleep_ms() or gemu_display_poll().
 */
