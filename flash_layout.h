/*
 * FLASH_X Host Flash Partition Layout — PIC32CM5164LS00048 (512 KB total)
 *
 *   [0x00000000 - 0x00008FFF]  36 KB  Host Programmer Code (static, >20 KB reserve)
 *   [0x00009000 - 0x0000901F]  32 B   fw_store_hdr_t (magic, size, CRC-32, ready)
 *   [0x00009020 - 0x0003FFFF] ~220 KB Target binary payload (written by Wi-Fi / UART)
 *   [0x00040000 - 0x0007FFFF] 256 KB  Unused Non-Secure Flash
 */

#ifndef FLASH_LAYOUT_H
#define FLASH_LAYOUT_H

#define PROG_FLASH_START    (0x00000000UL)
#define PROG_FLASH_SIZE     (0x00009000UL)  /*  36 KB */
#define PROG_FLASH_END      (PROG_FLASH_START + PROG_FLASH_SIZE - 1UL)

#define FW_STORE_START      (0x00009000UL)
#define FW_STORE_SIZE       (0x00037000UL)  /* 220 KB */
#define FW_STORE_END        (FW_STORE_START + FW_STORE_SIZE - 1UL)

#define FW_STORE_HDR_SIZE   (32UL)
#define FW_STORE_DATA_ADDR  (FW_STORE_START + FW_STORE_HDR_SIZE)
#define FW_STORE_MAX_LEN    (FW_STORE_SIZE - FW_STORE_HDR_SIZE)

#define FW_STORE_MAGIC      (0x46584657UL)  /* "FXFW" */
#define FW_STORE_VERSION    (1UL)
#define FW_STORE_READY      (0x52454144UL)  /* "READ" */

#define HOST_TOTAL_FLASH    (0x00080000UL)  /* 512 KB */

#endif /* FLASH_LAYOUT_H */
