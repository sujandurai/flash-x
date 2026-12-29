/*
 * Dynamic Firmware Registry — reads target firmware STRAIGHT from FW_STORE
 * (0x00009000 header + 0x00009020 payload) written over Wi-Fi / UART.
 *
 * No hardcoded slave firmware inside host code: change the target image by
 * writing to 0x00009000..0x0003FFFF — NEVER touch main.c / newmain.c again!
 */

#include <stddef.h>
#include "fw_registry.h"
#include "fw_store.h"

static fw_slot_t g_dyn_slot;

const fw_slot_t *fw_registry_get(target_family_t family)
{
    fw_store_hdr_t hdr;
    const uint8_t *payload = NULL;

    if (!fw_store_get_valid(&hdr, &payload)) {
        return NULL;
    }

    /* target_id == 0 means "use for whichever connected PIC32 matches" */
    if (hdr.target_id != 0UL && hdr.target_id != (uint32_t)family) {
        return NULL;
    }

    g_dyn_slot.family    = family;
    g_dyn_slot.name      = fw_registry_name(family);
    g_dyn_slot.base_addr = hdr.base_addr;
    g_dyn_slot.data      = payload;
    g_dyn_slot.len       = hdr.image_size;
    return &g_dyn_slot;
}

const char *fw_registry_name(target_family_t family)
{
    switch (family) {
        case TARGET_PIC32CM_LS:      return "PIC32CM LS00/LS60";
        case TARGET_SAM_L11:         return "SAM L11";
        case TARGET_PIC32CM_LE:      return "PIC32CM LE00";
        case TARGET_SAM_L10:         return "SAM L10";
        case TARGET_PIC32CM_MC_JH:   return "PIC32CM MC00/JH00/JH01";
        case TARGET_SAM_D21_L21_C21: return "SAM D21/D20/L21/C21";
        case TARGET_SAM_D51_E5X:     return "SAM D51/E51/E53/E54";
        case TARGET_PIC32CM_GC:      return "PIC32CM GC00";
        default:                     return "Unknown";
    }
}
