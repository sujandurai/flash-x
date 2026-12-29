#ifndef TARGET_ID_H
#define TARGET_ID_H

#include <stdint.h>

typedef enum {
    TARGET_NONE = 0,

    /* ARM SWD — NVMCTRL U2802 (Secure alias 0x41005000, byte addr, 64B/256B) */
    TARGET_PIC32CM_LS,          /* PIC32CM LS00 / LS60 */
    TARGET_SAM_L11,             /* SAM L11 */

    /* ARM SWD — NVMCTRL U2802 (Non-Secure 0x41004000, byte addr, 64B/256B) */
    TARGET_PIC32CM_LE,          /* PIC32CM LE00 */
    TARGET_SAM_L10,             /* SAM L10 */

    /* ARM SWD — NVMCTRL U2207 (0x41004000, halfword addr, 64B/256B) */
    TARGET_PIC32CM_MC_JH,       /* PIC32CM MC00 / JH00 / JH01 */
    TARGET_SAM_D21_L21_C21,     /* SAM D21 / D20 / D11 / D10 / L21 / C20 / C21 */

    /* ARM SWD — NVMCTRL U2409 (0x41004000, byte addr, 512B/8192B, CTRLB cmds) */
    TARGET_SAM_D51_E5X,         /* SAM D51 / E51 / E53 / E54 */

    /* ARM SWD — Polaris DSU + FCW (0x44004000, BFM 0x08000000 + PFM 0x0C000000) */
    TARGET_PIC32CM_GC,          /* PIC32CM GC00 (e.g. PIC32CM5112GC00048) */

    TARGET_COUNT
} target_family_t;

typedef enum {
    PROG_OK = 0,
    PROG_ERR_NO_TARGET   = 2,
    PROG_ERR_ERASE       = 3,
    PROG_ERR_WRITE       = 4,
    PROG_ERR_VERIFY      = 5,
    PROG_ERR_NO_IMAGE    = 6,
    PROG_ERR_LOCKED      = 7
} prog_status_t;

typedef struct {
    target_family_t  family;
    const char      *name;
    uint32_t         base_addr;
    const uint8_t   *data;
    uint32_t         len;
} fw_slot_t;

typedef void (*prog_delay_ms_fn)(uint32_t ms);
typedef void (*prog_progress_fn)(void);

#endif /* TARGET_ID_H */
