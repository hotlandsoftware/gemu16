#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Milliseconds since Windows started (to gemu_win16_timer_begin()'s few ms). */
uint32_t gemu_host_ms(void);

/* Wait, letting this and every other program's messages through: Windows 3.1
 * runs nothing else until we ask for a message. */
void     gemu_sleep_ms(unsigned ms);
/* How many times gemu_sleep_ms() has been called (the frame skip counts). */
unsigned gemu_sleeps(void);

/* Whether path ends in ext (".8o"), in either case: DOS names are capitals. */
bool gemu_path_has_ext(const char *path, const char *ext);
