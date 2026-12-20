/* ANTIC and GTIA's save state: see antic_state.h. */
#include "antic_state.h"
#include "gemu/dev/state.h"
#include <stdio.h>

#define M(member) (ok &= GEMU_STATE_MEMBER(d, prefix, x, member))

/* Antic, in order.  Excluded:
 *   lines_total, pal     configuration (NTSC or PAL)
 *   mem, mem_ud          the wiring
 *   warned_modes         which unsupported modes have been reported
 * (GEMU16: the frame, GEMU's pixels, is the two halves of rows, one item) */
bool antic_state_add(GemuDevice *d, const char *prefix, Antic *x) {
    bool ok = true;
    M(dmactl); M(chactl); M(hscrol); M(vscrol); M(pmbase); M(chbase);
    M(nmien); M(nmist); M(dlist); M(scanline); M(line_begun); M(wsync);
    M(colpm); M(colpf); M(colbk);
    M(prior); M(gractl); M(consol_w);
    M(hposp); M(hposm); M(sizep); M(sizem); M(grafp); M(grafm);
    {
        char name[72];
        snprintf(name, sizeof name, "%spixels", prefix);
        ok &= gemu_state_add_blocks(d, name, (void *const *)x->half,
                                    (size_t)ANTIC_FB_W * (ANTIC_FB_H / 2), 2);
    }
    return ok;
}
