#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* (GEMU16) A uint64_t from its 32-bit halves, and its high half: Watcom
 * makes (uint64_t)hi << 32 and q >> 32 calls to __U8LS / __U8RS, shifts a
 * bit at a time - slow enough to matter in a machine's cycle count. */
typedef union { uint64_t q; uint32_t d[2]; } GemuU64;      /* x86: d[0] low */
static inline uint64_t gemu_u64(uint32_t hi, uint32_t lo) {
    GemuU64 u;
    u.d[0] = lo; u.d[1] = hi;
    return u.q;
}
static inline uint32_t gemu_u64_hi(uint64_t q) {
    GemuU64 u;
    u.q = q;
    return u.d[1];
}

/* Milliseconds since Windows started (to gemu_win16_timer_begin()'s few ms). */
uint32_t gemu_host_ms(void);

/* Wait, letting this and every other program's messages through: Windows 3.1
 * runs nothing else until we ask for a message. */
void     gemu_sleep_ms(unsigned ms);
/* How many times gemu_sleep_ms() has been called (the frame skip counts). */
unsigned gemu_sleeps(void);

/* Whether path ends in ext (".8o"), in either case: DOS names are capitals. */
bool gemu_path_has_ext(const char *path, const char *ext);

/* Where GEMU keeps a file of its own (~/.gemu/FILE; NVRAM, say): here
 * beside the program (the core: GCMOS.EXE ...), in its directory, which is
 * there - ensure_parent_dir has nothing to do. */
void gemu_config_path(char *out, size_t len, const char *file);
void gemu_ensure_parent_dir(const char *path);
