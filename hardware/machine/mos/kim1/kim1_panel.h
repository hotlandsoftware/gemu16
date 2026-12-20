#pragma once
/*
 * The KIM-1's front panel as the window shows it: the six LED digits from
 * the segments the 6530-002 drives (Kim1State.seg_cache) and the keypad,
 * its keys lit while held.  Drawn in colour indices (Kim1State.px), only
 * what changed since the last time; kim1_pal[] gives their colours.
 * (GEMU16: px is the core screen's rows, and there's no ARGB copy.)
 */
#include "machine_kim1.h"

#define KIM1_PAL_MASK 7u
extern const uint32_t kim1_pal[KIM1_PAL_MASK + 1];

/* px made to show the digits and keys as they are now. */
void            kim1_render_fb(Kim1State *s);
/* The key under the window's pointer while its button is down (a
 * KIM1_ACT_ bit), or 0. */
uint32_t        kim1_pointer_key(Kim1State *s);
