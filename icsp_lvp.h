#ifndef ICSP_LVP_H
#define ICSP_LVP_H

#include "target_id.h"

/*
 * Probe modern 8-bit PIC ICSP LVP (3.3 V: MCLR=PA03, PGEC=PA04, PGED=PA05),
 * auto-detect PIC18F Qxx vs PIC16F1xxxx via Device ID, and flash the
 * registered firmware image if one is loaded in fw_registry.
 */
prog_status_t icsp_lvp_probe_and_flash(prog_delay_ms_fn delay_ms,
                                       prog_progress_fn on_progress,
                                       target_family_t *detected_out);

#endif /* ICSP_LVP_H */
