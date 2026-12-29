#ifndef GC00_PROG_H
#define GC00_PROG_H

#include "target_id.h"

/*
 * Program PIC32CM5112GC00048 (Polaris DSU + FCW, DPIDR=0x6BA02477) over SWD.
 * Writes embedded PD07 100 ms blink image: BFM (0x08000000) + PFM (0x0C000000).
 */
prog_status_t gc00_probe_and_flash(prog_delay_ms_fn delay_ms,
                                   prog_progress_fn on_progress,
                                   target_family_t *detected_out);

#endif /* GC00_PROG_H */
