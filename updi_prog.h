#ifndef UPDI_PROG_H
#define UPDI_PROG_H

#include "target_id.h"

/*
 * Probe modern AVR UPDI (single-wire 8E2 on PA05), read 16-byte SIB to identify
 * tinyAVR / megaAVR-0 (ATmega4809) vs AVR-Dx (AVR128DA/DB/DD/EA), and flash
 * the registered firmware image if one is loaded in fw_registry.
 */
prog_status_t updi_probe_and_flash(prog_delay_ms_fn delay_ms,
                                   prog_progress_fn on_progress,
                                   target_family_t *detected_out);

#endif /* UPDI_PROG_H */
