/*
 * Runtime Target Firmware Partition Manager (FW_STORE: 0x00009000 - 0x0003FFFF)
 *
 * Host code (0x00000000 - 0x00008FFF) NEVER needs to be changed or recompiled
 * when new target firmware arrives over Wi-Fi / UART.
 *
 * All flash writes are hard-guarded to [FW_STORE_START, FW_STORE_END] so an
 * incoming image can NEVER corrupt the host programmer itself.
 */

#include <xc.h>
#include <stddef.h>
#include <string.h>
#include "fw_store.h"

#define HOST_NVM_PAGE_SIZE   (64UL)
#define HOST_NVM_ROW_SIZE    (256UL)

uint32_t fw_store_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0UL; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0U; b < 8U; b++) {
            if ((crc & 1UL) != 0UL) {
                crc = (crc >> 1) ^ 0xEDB88320UL;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

uint32_t fw_store_crc32_final(uint32_t crc)
{
    return ~crc;
}

uint32_t fw_store_crc32(const uint8_t *data, uint32_t len)
{
    return fw_store_crc32_final(fw_store_crc32_update(0xFFFFFFFFUL, data, len));
}

bool fw_store_get_valid(fw_store_hdr_t *hdr_out, const uint8_t **data_out)
{
    const fw_store_hdr_t *hdr = (const fw_store_hdr_t *)FW_STORE_START;
    const uint8_t *payload    = (const uint8_t *)FW_STORE_DATA_ADDR;

    if (hdr->magic != FW_STORE_MAGIC || hdr->version != FW_STORE_VERSION) {
        return false;
    }
    if (hdr->ready_flag != FW_STORE_READY) {
        return false;
    }
    if (hdr->image_size == 0UL || hdr->image_size > FW_STORE_MAX_LEN) {
        return false;
    }
    if (fw_store_crc32(payload, hdr->image_size) != hdr->crc32) {
        return false;
    }

    if (hdr_out != NULL)  *hdr_out  = *hdr;
    if (data_out != NULL) *data_out = payload;
    return true;
}

static bool host_nvm_wait_ready(void)
{
    for (uint32_t i = 0UL; i < 50000UL; i++) {
        if ((NVMCTRL_SEC_REGS->NVMCTRL_STATUS & NVMCTRL_STATUS_READY_Msk) != 0U) {
            uint8_t fl = NVMCTRL_SEC_REGS->NVMCTRL_INTFLAG;
            if ((fl & (NVMCTRL_INTFLAG_PROGE_Msk | NVMCTRL_INTFLAG_LOCKE_Msk |
                       NVMCTRL_INTFLAG_NVME_Msk  | NVMCTRL_INTFLAG_KEYE_Msk)) != 0U) {
                NVMCTRL_SEC_REGS->NVMCTRL_INTFLAG = 0x3FU;
                return false;
            }
            return true;
        }
    }
    return false;
}

static bool host_nvm_erase_row(uint32_t addr)
{
    /* Strict safety guard: NEVER erase outside FW_STORE */
    if (addr < FW_STORE_START || (addr + HOST_NVM_ROW_SIZE - 1UL) > FW_STORE_END) {
        return false;
    }
    if (!host_nvm_wait_ready()) return false;
    NVMCTRL_SEC_REGS->NVMCTRL_ADDR  = addr;
    NVMCTRL_SEC_REGS->NVMCTRL_CTRLA = NVMCTRL_CTRLA_CMD_ER | NVMCTRL_CTRLA_CMDEX_KEY;
    return host_nvm_wait_ready();
}

static bool host_nvm_write_page64(uint32_t page_addr, const uint8_t page[HOST_NVM_PAGE_SIZE])
{
    /* Strict safety guard: NEVER write outside FW_STORE */
    if (page_addr < FW_STORE_START || (page_addr + HOST_NVM_PAGE_SIZE - 1UL) > FW_STORE_END) {
        return false;
    }
    if ((page_addr & (HOST_NVM_PAGE_SIZE - 1UL)) != 0UL) {
        return false;
    }

    if (!host_nvm_wait_ready()) return false;
    NVMCTRL_SEC_REGS->NVMCTRL_CTRLC = NVMCTRL_CTRLC_MANW_Msk;
    NVMCTRL_SEC_REGS->NVMCTRL_CTRLA = NVMCTRL_CTRLA_CMD_PBC | NVMCTRL_CTRLA_CMDEX_KEY;
    if (!host_nvm_wait_ready()) return false;

    NVMCTRL_SEC_REGS->NVMCTRL_ADDR = 0x00000000UL; /* Select FLASH array */
    volatile uint32_t *dst = (volatile uint32_t *)page_addr;
    for (uint32_t i = 0UL; i < (HOST_NVM_PAGE_SIZE / 4UL); i++) {
        uint32_t w;
        memcpy(&w, &page[i * 4UL], 4U);
        dst[i] = w;
    }

    NVMCTRL_SEC_REGS->NVMCTRL_ADDR  = page_addr;
    NVMCTRL_SEC_REGS->NVMCTRL_CTRLA = NVMCTRL_CTRLA_CMD_WP | NVMCTRL_CTRLA_CMDEX_KEY;
    if (!host_nvm_wait_ready()) return false;

    NVMCTRL_SEC_REGS->NVMCTRL_CTRLA = NVMCTRL_CTRLA_CMD_INVALL | NVMCTRL_CTRLA_CMDEX_KEY;
    return host_nvm_wait_ready();
}

/* Staging buffer for partial 64-byte page writes */
static uint8_t  g_page_buf[HOST_NVM_PAGE_SIZE];
static uint32_t g_page_base = 0xFFFFFFFFUL;

bool fw_store_erase_for_size(uint32_t payload_len)
{
    if (payload_len == 0UL || payload_len > FW_STORE_MAX_LEN) {
        return false;
    }

    uint32_t total = FW_STORE_HDR_SIZE + payload_len;
    uint32_t end_aligned = (total + HOST_NVM_ROW_SIZE - 1UL) & ~(HOST_NVM_ROW_SIZE - 1UL);

    NVMCTRL_SEC_REGS->NVMCTRL_INTFLAG = 0x3FU;
    NVMCTRL_SEC_REGS->NVMCTRL_CTRLC   = NVMCTRL_CTRLC_MANW_Msk;

    for (uint32_t off = 0UL; off < end_aligned; off += HOST_NVM_ROW_SIZE) {
        if (!host_nvm_erase_row(FW_STORE_START + off)) {
            return false;
        }
    }

    g_page_base = 0xFFFFFFFFUL;
    memset(g_page_buf, 0xFF, sizeof(g_page_buf));
    return true;
}

static bool flush_staged_page(void)
{
    if (g_page_base == 0xFFFFFFFFUL) {
        return true;
    }
    bool ok = host_nvm_write_page64(g_page_base, g_page_buf);
    g_page_base = 0xFFFFFFFFUL;
    memset(g_page_buf, 0xFF, sizeof(g_page_buf));
    return ok;
}

bool fw_store_write_payload(uint32_t offset, const uint8_t *data, uint32_t len)
{
    if (offset > FW_STORE_MAX_LEN || len > (FW_STORE_MAX_LEN - offset)) {
        return false;
    }

    for (uint32_t i = 0UL; i < len; i++) {
        uint32_t addr = FW_STORE_DATA_ADDR + offset + i;
        uint32_t page = addr & ~(HOST_NVM_PAGE_SIZE - 1UL);

        if (page != g_page_base) {
            if (!flush_staged_page()) return false;
            g_page_base = page;
            memcpy(g_page_buf, (const void *)page, HOST_NVM_PAGE_SIZE);
        }
        g_page_buf[addr - page] = data[i];
    }
    return true;
}

bool fw_store_commit_header(uint32_t target_id, uint32_t base_addr,
                            uint32_t image_size, uint32_t crc32)
{
    if (!flush_staged_page()) {
        return false;
    }
    if (image_size == 0UL || image_size > FW_STORE_MAX_LEN) {
        return false;
    }

    /* Verify written payload matches expected CRC-32 before committing header */
    if (fw_store_crc32((const uint8_t *)FW_STORE_DATA_ADDR, image_size) != crc32) {
        return false;
    }

    /* Merge header into first 64-byte page (preserving payload bytes 32..63!) */
    uint8_t page0[HOST_NVM_PAGE_SIZE];
    memcpy(page0, (const void *)FW_STORE_START, HOST_NVM_PAGE_SIZE);

    fw_store_hdr_t hdr;
    hdr.magic      = FW_STORE_MAGIC;
    hdr.version    = FW_STORE_VERSION;
    hdr.target_id  = target_id;
    hdr.base_addr  = base_addr;
    hdr.image_size = image_size;
    hdr.crc32      = crc32;
    hdr.ready_flag = FW_STORE_READY;
    hdr.reserved   = 0xFFFFFFFFUL;
    memcpy(page0, &hdr, sizeof(hdr));

    return host_nvm_write_page64(FW_STORE_START, page0);
}
