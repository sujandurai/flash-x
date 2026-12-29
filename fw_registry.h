#ifndef FW_REGISTRY_H
#define FW_REGISTRY_H

#include "target_id.h"

const fw_slot_t *fw_registry_get(target_family_t family);
const char      *fw_registry_name(target_family_t family);

#endif /* FW_REGISTRY_H */
