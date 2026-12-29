#ifndef PIC32CM_PROG_H
#define PIC32CM_PROG_H

#include "target_id.h"

/*
 * Probe ARM SWD, auto-detect PIC32CM / SAM family from DSU.DID, select the
 * matching NVMCTRL driver (U2802 Secure/Non-Secure, U2207, or U2409), and
 * flash the image registered in fw_registry (if loaded).
 *
 * Returns PROG_ERR_NO_TARGET if no ARM SWD device responds.
 */
prog_status_t arm_swd_probe_and_flash(prog_delay_ms_fn delay_ms,
                                      prog_progress_fn on_progress,
                                      target_family_t *detected_out);

#endif /* PIC32CM_PROG_H */
