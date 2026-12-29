#ifndef UART_OTA_H
#define UART_OTA_H

#include <stdbool.h>

/*
 * Non-blocking UART / Wi-Fi firmware receiver on SERCOM3 (PB09 RX, 115200 8N1).
 *
 * Frame format sent by Wi-Fi module (ESP32) or PC:
 *   Bytes  0.. 3 : Magic "FXFW" (0x46 0x58 0x46 0x57)
 *   Bytes  4.. 7 : target_id  (uint32 LE; 0 = auto, 1 = PIC32CM_LS, 8 = PIC32CM_GC)
 *   Bytes  8..11 : base_addr  (uint32 LE; e.g. 0x00000000)
 *   Bytes 12..15 : image_size (uint32 LE; 1 .. FW_STORE_MAX_LEN)
 *   Bytes 16..19 : crc32      (uint32 LE; IEEE CRC-32 of payload bytes)
 *   Bytes 20..   : raw target binary payload (image_size bytes)
 *
 * Returns true ONCE when a complete, CRC-verified image has been saved into
 * FW_STORE (0x00009000) and is ready to flash straight into the slave!
 */
bool uart_ota_poll(void);

#endif /* UART_OTA_H */
