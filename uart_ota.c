/*
 * Non-blocking Wi-Fi / UART OTA Receiver -> writes directly into FW_STORE (0x00009000)
 *
 * Host code (0x00000000 - 0x00008FFF) stays 100% static forever:
 * whenever a Wi-Fi module (ESP32 / LTE / PC) streams a new firmware frame,
 * it is erased, written into 0x00009000..0x0003FFFF, CRC-32 verified, and
 * immediately auto-flashed onto the connected PIC32 slave!
 */

#include <xc.h>
#include <stdint.h>
#include <string.h>
#include "uart_ota.h"
#include "fw_store.h"
#include "uart_log.h"

typedef enum {
    OTA_SYNC = 0,
    OTA_HDR,
    OTA_DATA
} ota_state_t;

static ota_state_t g_state = OTA_SYNC;
static uint8_t     g_sync_idx = 0U;
static uint8_t     g_hdr_buf[16];
static uint8_t     g_hdr_idx = 0U;
static uint32_t    g_target_id = 0UL;
static uint32_t    g_base_addr = 0UL;
static uint32_t    g_img_size  = 0UL;
static uint32_t    g_expected_crc = 0UL;
static uint32_t    g_rx_offset = 0UL;
static uint8_t     g_chunk[64];
static uint8_t     g_chunk_idx = 0U;

static inline bool uart_rx_available(void)
{
    return (SERCOM3_REGS->USART_INT.SERCOM_INTFLAG & SERCOM_USART_INT_INTFLAG_RXC_Msk) != 0U;
}

static inline uint8_t uart_rx_byte(void)
{
    return (uint8_t)(SERCOM3_REGS->USART_INT.SERCOM_DATA & 0xFFU);
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return ((uint32_t)p[0])       |
           ((uint32_t)p[1] << 8)  |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void ota_reset(void)
{
    g_state = OTA_SYNC;
    g_sync_idx = 0U;
    g_hdr_idx = 0U;
    g_rx_offset = 0UL;
    g_chunk_idx = 0U;
}

bool uart_ota_poll(void)
{
    static const uint8_t SYNC[4] = { 'F', 'X', 'F', 'W' };

    while (uart_rx_available()) {
        uint8_t b = uart_rx_byte();

        switch (g_state) {
            case OTA_SYNC:
                if (b == SYNC[g_sync_idx]) {
                    g_sync_idx++;
                    if (g_sync_idx == 4U) {
                        g_sync_idx = 0U;
                        g_hdr_idx = 0U;
                        g_state = OTA_HDR;
                    }
                } else {
                    g_sync_idx = (b == SYNC[0]) ? 1U : 0U;
                }
                break;

            case OTA_HDR:
                g_hdr_buf[g_hdr_idx++] = b;
                if (g_hdr_idx == 16U) {
                    g_target_id    = read_u32_le(&g_hdr_buf[0]);
                    g_base_addr    = read_u32_le(&g_hdr_buf[4]);
                    g_img_size     = read_u32_le(&g_hdr_buf[8]);
                    g_expected_crc = read_u32_le(&g_hdr_buf[12]);

                    if (g_img_size == 0UL || g_img_size > FW_STORE_MAX_LEN) {
                        uart_log_puts("\r\n[OTA] ERR: Invalid size\r\n");
                        ota_reset();
                        break;
                    }
                    uart_log_puts("\r\n[OTA] Receiving ");
                    uart_log_u32(g_img_size);
                    uart_log_puts(" B into FW_STORE (0x00009000)...\r\n");

                    if (!fw_store_erase_for_size(g_img_size)) {
                        uart_log_puts("[OTA] ERR: Flash erase failed\r\n");
                        ota_reset();
                        break;
                    }
                    g_rx_offset = 0UL;
                    g_chunk_idx = 0U;
                    g_state = OTA_DATA;
                }
                break;

            case OTA_DATA:
                g_chunk[g_chunk_idx++] = b;
                if (g_chunk_idx == sizeof(g_chunk) || (g_rx_offset + g_chunk_idx) == g_img_size) {
                    if (!fw_store_write_payload(g_rx_offset, g_chunk, g_chunk_idx)) {
                        uart_log_puts("[OTA] ERR: Flash write failed\r\n");
                        ota_reset();
                        break;
                    }
                    g_rx_offset += g_chunk_idx;
                    g_chunk_idx = 0U;

                    if (g_rx_offset >= g_img_size) {
                        if (fw_store_commit_header(g_target_id, g_base_addr,
                                                   g_img_size, g_expected_crc)) {
                            uart_log_puts("[OTA] OK! Stored & CRC-32 verified. Flashing slave...\r\n");
                            ota_reset();
                            return true;
                        } else {
                            uart_log_puts("[OTA] ERR: CRC-32 mismatch! Rejected.\r\n");
                            ota_reset();
                        }
                    }
                }
                break;
        }
    }
    return false;
}
