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

/* Real-time pacing, for a machine that runs hz frames a second: call once
 * per frame, and it waits until the frame is due.  More than 250 ms behind,
 * it starts over from here.  Zeroed is a pace not started. */
typedef struct {
    bool     paced;
    uint32_t base_ms;      /* when frame 0 was due */
    unsigned frames;       /* since then (a second's worth at most) */
} GemuPace;

void gemu_pace_frame(GemuPace *p, unsigned hz);
void gemu_pace_reset(GemuPace *p);

/* Whether path ends in ext (".8o"), in either case: DOS names are capitals. */
bool gemu_path_has_ext(const char *path, const char *ext);
