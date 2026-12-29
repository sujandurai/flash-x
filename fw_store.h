#ifndef FW_STORE_H
#define FW_STORE_H

#include <stdint.h>
#include <stdbool.h>
#include "flash_layout.h"

/* Self-describing 32-byte header located at FW_STORE_START (0x00009000) */
typedef struct {
    uint32_t magic;       /* FW_STORE_MAGIC  (0x46584657 = "FXFW") */
    uint32_t version;     /* FW_STORE_VERSION (1) */
    uint32_t target_id;   /* target_family_t (0 = auto / match connected PIC32) */
    uint32_t base_addr;   /* Slave flash start address (e.g. 0x00000000) */
    uint32_t image_size;  /* Payload length in bytes (1 .. FW_STORE_MAX_LEN) */
    uint32_t crc32;       /* IEEE CRC-32 over payload[0..image_size-1] */
    uint32_t ready_flag;  /* FW_STORE_READY (0x52454144) when completely stored */
    uint32_t reserved;    /* 0xFFFFFFFF */
} fw_store_hdr_t;

/* Compute IEEE CRC-32 incrementally or over a buffer */
uint32_t fw_store_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len);
uint32_t fw_store_crc32_final(uint32_t crc);
uint32_t fw_store_crc32(const uint8_t *data, uint32_t len);

/* Read & validate header + CRC-32 directly from host Flash at 0x00009000 */
bool fw_store_get_valid(fw_store_hdr_t *hdr_out, const uint8_t **data_out);

/* Self-programming API (hard-restricted to 0x00009000..0x0003FFFF ONLY!) */
bool fw_store_erase_for_size(uint32_t payload_len);
bool fw_store_write_payload(uint32_t offset, const uint8_t *data, uint32_t len);
bool fw_store_commit_header(uint32_t target_id, uint32_t base_addr,
                            uint32_t image_size, uint32_t crc32);

#endif /* FW_STORE_H */
