/*
 * Multi-Family ARM SWD Flash Programmer (Auto-Detect via DSU.DID)
 *
 * Implements the EXACT Microchip Boot ROM handshake from PIC32CM-LS_DFP
 * dap_cortex-m23.py for U2802 devices (PIC32CM LS00/LS60/LE00, SAM L10/L11),
 * plus standard DSU/NVMCTRL flows for U2207 (MC00/JH00/JH01/SAM D21/L21/C21)
 * and U2409 (SAM D51/E51/E53/E54).
 */

#include <stddef.h>
#include "pic32cm_prog.h"
#include "gc00_prog.h"
#include "fw_registry.h"
#include "swd.h"
#include "uart_log.h"

/* DSU external address space (same on all Microchip PIC32CM / SAM Cortex-M MCUs) */
#define TGT_DSU_CTRL        (0x41002100UL)
#define TGT_DSU_STATUSA     (0x41002101UL)
#define TGT_DSU_STATUSB     (0x41002102UL)
#define TGT_DSU_DID         (0x41002118UL)
#define TGT_DSU_BCC0        (0x41002120UL)  /* Host -> Boot ROM */
#define TGT_DSU_BCC1        (0x41002124UL)  /* Boot ROM -> Host */

#define DSU_CTRL_CE         (0x10U)
#define DSU_STATUSA_DONE    (0x01U)
#define DSU_STATUSA_CRSTEXT (0x02U)
#define DSU_STATUSA_BERR    (0x04U)
#define DSU_STATUSA_FAIL    (0x08U)
#define DSU_STATUSA_PERR    (0x10U)
#define DSU_STATUSA_BREXT   (0x20U)
#define DSU_STATUSB_PROT    (0x01U)
#define DSU_STATUSB_DAL_MSK (0x03U)
#define DSU_STATUSB_BCCD0   (1U << 6)
#define DSU_STATUSB_BCCD1   (1U << 7)
#define DSU_DAL_FULL        (0x02U)

/* PIC32CM LS/LE & SAM L10/L11 Boot ROM commands & responses */
#define BROM_CMD_INIT       (0x44424755UL)
#define BROM_CMD_EXIT       (0x444247AAUL)
#define BROM_CMD_CE_ALL     (0x444247E2UL)  /* LS00/LS60/L11 ChipErase_ALL */
#define BROM_CMD_CE_NS      (0x444247E3UL)  /* L10/LE00 ChipErase */
#define BROM_SIG_COMM       (0xEC000020UL)
#define BROM_SIG_SUCCESS    (0xEC000021UL)
#define BROM_SIG_LOCKED     (0xEC000022UL)
#define BROM_SIG_CMD_VALID  (0xEC000024UL)
#define BROM_SIG_BOOT_OK    (0xEC000039UL)

/* ARM CoreSight Debug Registers */
#define TGT_DHCSR           (0xE000EDF0UL)
#define TGT_DEMCR           (0xE000EDFCUL)
#define DHCSR_DBGKEY        (0xA05F0000UL)
#define DHCSR_C_DEBUGEN     (1UL << 0)
#define DHCSR_C_HALT        (1UL << 1)
#define DHCSR_S_HALT        (1UL << 17)
#define DEMCR_VC_CORERESET  (1UL << 0)

typedef enum {
    NVM_IP_U2802_SEC = 0,   /* PIC32CM LS00/LS60, SAM L11 */
    NVM_IP_U2802_NS,        /* PIC32CM LE00, SAM L10 */
    NVM_IP_U2207,           /* PIC32CM MC00/JH00/JH01, SAM D21/L21/C21 */
    NVM_IP_U2409            /* SAM D51/E51/E53/E54 */
} nvm_ip_t;

typedef struct {
    target_family_t family;
    nvm_ip_t        ip;
    uint32_t        nvm_base;
    uint32_t        page_size;
    uint32_t        erase_size;
    bool            is_u2802;
    bool            has_dal;
} arm_chip_info_t;

static bool identify_arm_did(uint32_t did, arm_chip_info_t *info)
{
    uint32_t proc   = (did >> 28) & 0xFU;
    uint32_t family = (did >> 23) & 0x1FU;
    uint32_t series = (did >> 16) & 0x3FU;

    /* Cortex-M23: PIC32CM LE/LS & SAM L10/L11 (PROCESSOR=2, FAMILY=1) */
    if (proc == 2U && family == 1U) {
        if (series == 6U || series == 7U) { /* PIC32CM LS00 / LS60 */
            *info = (arm_chip_info_t){ TARGET_PIC32CM_LS, NVM_IP_U2802_SEC, 0x41005000UL, 64UL, 256UL, true, true };
            return true;
        }
        if (series == 3U) { /* SAM L11 */
            *info = (arm_chip_info_t){ TARGET_SAM_L11, NVM_IP_U2802_SEC, 0x41005000UL, 64UL, 256UL, true, true };
            return true;
        }
        if (series == 5U) { /* PIC32CM LE00 */
            *info = (arm_chip_info_t){ TARGET_PIC32CM_LE, NVM_IP_U2802_NS, 0x41004000UL, 64UL, 256UL, true, false };
            return true;
        }
        if (series == 4U) { /* SAM L10 */
            *info = (arm_chip_info_t){ TARGET_SAM_L10, NVM_IP_U2802_NS, 0x41004000UL, 64UL, 256UL, true, false };
            return true;
        }
    }

    /* Cortex-M0+: PIC32CM MC00 / JH00 / JH01 */
    if (proc == 1U && family == 2U) {
        *info = (arm_chip_info_t){ TARGET_PIC32CM_MC_JH, NVM_IP_U2207, 0x41004000UL, 64UL, 256UL, false, false };
        return true;
    }

    /* Cortex-M0+: SAM D/L21/C21 */
    if (proc == 1U && (family == 0U || family == 1U)) {
        *info = (arm_chip_info_t){ TARGET_SAM_D21_L21_C21, NVM_IP_U2207, 0x41004000UL, 64UL, 256UL, false, false };
        return true;
    }

    /* Cortex-M4F: SAM D51 / E51 / E53 / E54 */
    if (proc == 6U && (family == 0U || family == 3U)) {
        *info = (arm_chip_info_t){ TARGET_SAM_D51_E5X, NVM_IP_U2409, 0x41004000UL, 512UL, 8192UL, false, false };
        return true;
    }

    return false;
}

static const char *ls_part_name(uint32_t did)
{
    switch (did & 0xFFU) {
        case 0x00U: return "PIC32CM5164LS00100";
        case 0x01U: return "PIC32CM5164LS00064";
        case 0x02U: return "PIC32CM5164LS00048";
        case 0x04U: return "PIC32CM2532LS00100";
        case 0x05U: return "PIC32CM2532LS00064";
        case 0x06U: return "PIC32CM2532LS00048";
        case 0x0AU: return "PIC32CM1216LS00048";
        case 0x0BU: return "PIC32CM1216LS00032";
        default:    return "PIC32CM LS00/LS60";
    }
}

static void print_arm_banner(const arm_chip_info_t *chip, uint32_t did)
{
    uart_log_puts("\r\n----------------------------------------------\r\n");
    uart_log_puts(" CONNECTED BOARD : ");
    switch (chip->family) {
        case TARGET_PIC32CM_LS:
            uart_log_puts("PIC32CM LS00 Curiosity Nano+ Touch\r\n MCU             : ");
            uart_log_puts(ls_part_name(did));
            uart_log_puts("\r\n PROTOCOL        : ARM SWD (NVMCTRL_SEC)\r\n FLASH IMAGE     : FW_STORE @ 0x00009020\r\n");
            break;
        case TARGET_PIC32CM_LE:
            uart_log_puts("PIC32CM LE00 Curiosity Board\r\n MCU             : PIC32CM LE00\r\n PROTOCOL        : ARM SWD (NVMCTRL)\r\n");
            break;
        case TARGET_SAM_L11:
            uart_log_puts("SAM L11 Xplained Pro\r\n MCU             : ATSAML11\r\n PROTOCOL        : ARM SWD (NVMCTRL_SEC)\r\n");
            break;
        case TARGET_SAM_L10:
            uart_log_puts("SAM L10 Xplained Pro\r\n MCU             : ATSAML10\r\n PROTOCOL        : ARM SWD (NVMCTRL)\r\n");
            break;
        case TARGET_PIC32CM_MC_JH:
            uart_log_puts("PIC32CM MC00/JH01 Curiosity Nano\r\n MCU             : PIC32CM MC00/JH00/JH01\r\n PROTOCOL        : ARM SWD (NVMCTRL U2207)\r\n");
            break;
        case TARGET_SAM_D21_L21_C21:
            uart_log_puts("SAM D21/L21/C21 Board\r\n MCU             : ATSAMD21/L21/C21\r\n PROTOCOL        : ARM SWD (NVMCTRL U2207)\r\n");
            break;
        case TARGET_SAM_D51_E5X:
            uart_log_puts("SAM D51/E54 Board\r\n MCU             : ATSAMD51/E51/E53/E54\r\n PROTOCOL        : ARM SWD (NVMCTRL U2409)\r\n");
            break;
        default:
            uart_log_puts(fw_registry_name(chip->family));
            uart_log_puts("\r\n");
            break;
    }
    uart_log_puts(" DSU.DID         : ");
    uart_log_hex32(did);
    uart_log_puts("\r\n----------------------------------------------\r\n");
}

/* Official Microchip reset extension (hold SWCLK LOW while releasing nRST) */
static bool swd_reset_extension(prog_delay_ms_fn delay_ms, uint32_t *dpidr_out)
{
    swd_init();
    swd_rst_assert(true);
    delay_ms(10U);
    swd_rst_assert(false);
    delay_ms(15U);

    swd_jtag_to_swd();
    if (swd_debug_powerup(dpidr_out)) {
        return true;
    }

    /* Fallback: under-reset */
    swd_rst_assert(true);
    delay_ms(15U);
    swd_jtag_to_swd();
    if (swd_debug_powerup(dpidr_out)) {
        return true;
    }

    /* Fallback: normal connect */
    swd_rst_assert(false);
    delay_ms(15U);
    swd_jtag_to_swd();
    return swd_debug_powerup(dpidr_out);
}

static bool brom_read_reply(uint32_t *reply_out, uint32_t timeout_ms, prog_delay_ms_fn delay_ms)
{
    for (uint32_t t = 0; t < timeout_ms; t += 5U) {
        uint8_t sb = 0U;
        if (swd_mem_read8(TGT_DSU_STATUSB, &sb) && ((sb & DSU_STATUSB_BCCD1) != 0U)) {
            return swd_mem_read32(TGT_DSU_BCC1, reply_out);
        }
        delay_ms(5U);
    }
    return false;
}

static bool brom_send_word(uint32_t w, uint32_t timeout_ms, prog_delay_ms_fn delay_ms)
{
    if (!swd_mem_write32(TGT_DSU_BCC0, w)) {
        return false;
    }
    for (uint32_t t = 0; t < timeout_ms; t += 2U) {
        uint8_t sb = 0U;
        if (swd_mem_read8(TGT_DSU_STATUSB, &sb) && ((sb & DSU_STATUSB_BCCD0) == 0U)) {
            return true;
        }
        delay_ms(2U);
    }
    return false;
}

/* Official Microchip U2802 Boot ROM exit_reset_extension() -> returns real DAL */
static bool brom_enter_park_mode(prog_delay_ms_fn delay_ms, uint8_t *dal_out)
{
    uint8_t statusa = 0U;
    if (!swd_mem_read8(TGT_DSU_STATUSA, &statusa)) {
        return false;
    }
    if ((statusa & DSU_STATUSA_CRSTEXT) == 0U) {
        uart_log_puts("[BROM] CRSTEXT not set (STATUSA=");
        uart_log_hex32(statusa);
        uart_log_puts("), trying direct halt...\r\n");
        return false;
    }

    /* Clear CRSTEXT so Boot ROM runs initial validation */
    swd_mem_write8(TGT_DSU_STATUSA, DSU_STATUSA_CRSTEXT);
    delay_ms(10U);

    uint8_t sb = 0U;
    if (swd_mem_read8(TGT_DSU_STATUSB, &sb) && ((sb & DSU_STATUSB_BCCD1) != 0U)) {
        uint32_t err = 0UL;
        swd_mem_read32(TGT_DSU_BCC1, &err);
        uart_log_puts("[BROM] Validation err=");
        uart_log_hex32(err);
        uart_log_puts("\r\n");
        return false;
    }

    /* Request exit to park mode */
    if (!swd_mem_write32(TGT_DSU_BCC0, BROM_CMD_EXIT)) {
        return false;
    }

    uint32_t reply = 0UL;
    if (!brom_read_reply(&reply, 5000U, delay_ms)) {
        uart_log_puts("[BROM] Timeout waiting for park mode\r\n");
        return false;
    }
    uart_log_puts("[BROM] Park reply=");
    uart_log_hex32(reply);
    uart_log_puts("\r\n");

    if (reply == BROM_SIG_LOCKED) {
        if (dal_out != NULL) *dal_out = 0U;
        return true; /* Caller will run brom_chip_erase */
    }
    if (reply != BROM_SIG_BOOT_OK) {
        return false;
    }

    /* Halt CPU and read real DAL */
    swd_mem_write32(TGT_DHCSR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
    if (swd_mem_read8(TGT_DSU_STATUSB, &sb)) {
        if (dal_out != NULL) *dal_out = (uint8_t)(sb & DSU_STATUSB_DAL_MSK);
    }

    /* Release Boot ROM phase extension (BREXT) so CPU enters halted state */
    swd_mem_write8(TGT_DSU_STATUSA, DSU_STATUSA_BREXT);
    delay_ms(5U);
    return true;
}

/* Official Microchip U2802 Boot ROM Chip Erase (for locked DAL=0/1 parts) */
static bool brom_chip_erase(const arm_chip_info_t *chip, prog_delay_ms_fn delay_ms,
                            prog_progress_fn on_progress)
{
    uint32_t dpidr = 0UL;
    uart_log_puts("[BROM] Running Boot ROM Chip Erase...\r\n");

    if (!swd_reset_extension(delay_ms, &dpidr)) {
        return false;
    }
    uint8_t sa = 0U;
    if (!swd_mem_read8(TGT_DSU_STATUSA, &sa) || ((sa & DSU_STATUSA_CRSTEXT) == 0U)) {
        uart_log_puts("[BROM] No CRSTEXT for chip erase\r\n");
        return false;
    }

    swd_mem_write8(TGT_DSU_STATUSA, DSU_STATUSA_CRSTEXT);
    delay_ms(10U);

    /* Clear any pending BCC1 status */
    uint8_t sb = 0U;
    if (swd_mem_read8(TGT_DSU_STATUSB, &sb) && ((sb & DSU_STATUSB_BCCD1) != 0U)) {
        uint32_t dummy = 0UL;
        swd_mem_read32(TGT_DSU_BCC1, &dummy);
    }

    /* Enter Boot ROM command loop */
    swd_mem_write32(TGT_DSU_BCC0, BROM_CMD_INIT);
    uint32_t reply = 0UL;
    if (!brom_read_reply(&reply, 2000U, delay_ms) || reply != BROM_SIG_COMM) {
        uart_log_puts("[BROM] INIT reply=");
        uart_log_hex32(reply);
        uart_log_puts("\r\n");
        return false;
    }

    /* Send ChipErase command */
    uint32_t ce_cmd = chip->has_dal ? BROM_CMD_CE_ALL : BROM_CMD_CE_NS;
    swd_mem_write32(TGT_DSU_BCC0, ce_cmd);
    if (!brom_read_reply(&reply, 2000U, delay_ms) || reply != BROM_SIG_CMD_VALID) {
        uart_log_puts("[BROM] CE cmd reply=");
        uart_log_hex32(reply);
        uart_log_puts("\r\n");
        return false;
    }

    /* Default erased CEKEY is 4 x 0xFFFFFFFF (LS00/LS60/L11) */
    if (chip->has_dal) {
        for (uint8_t i = 0; i < 4U; i++) {
            if (!brom_send_word(0xFFFFFFFFUL, 500U, delay_ms)) {
                return false;
            }
        }
    }

    /* Wait up to 15 s for SIG_CMD_SUCCESS */
    for (uint32_t i = 0; i < 150U; i++) {
        if (on_progress != NULL && (i % 5U) == 0U) on_progress();
        if (brom_read_reply(&reply, 100U, delay_ms)) {
            uart_log_puts("[BROM] CE result=");
            uart_log_hex32(reply);
            uart_log_puts("\r\n");
            return reply == BROM_SIG_SUCCESS;
        }
    }
    return false;
}

static bool dsu_chip_erase_std(prog_delay_ms_fn delay_ms, prog_progress_fn on_progress)
{
    uart_log_puts("[SWD] Running DSU Chip Erase...\r\n");
    swd_mem_write8(TGT_DSU_STATUSA,
                   (uint8_t)(DSU_STATUSA_DONE | DSU_STATUSA_BERR |
                             DSU_STATUSA_FAIL | DSU_STATUSA_PERR));
    if (!swd_mem_write8(TGT_DSU_CTRL, DSU_CTRL_CE)) {
        return false;
    }
    for (uint32_t i = 0; i < 300U; i++) {
        uint8_t statusa = 0U;
        if (swd_mem_read8(TGT_DSU_STATUSA, &statusa)) {
            if ((statusa & (DSU_STATUSA_FAIL | DSU_STATUSA_PERR | DSU_STATUSA_BERR)) != 0U) {
                uart_log_puts("[ERR] DSU STATUSA=");
                uart_log_hex32(statusa);
                uart_log_puts("\r\n");
                return false;
            }
            if ((statusa & DSU_STATUSA_DONE) != 0U) {
                swd_mem_write8(TGT_DSU_STATUSA, DSU_STATUSA_DONE);
                uart_log_puts("[SWD] Chip Erase DONE\r\n");
                return true;
            }
        }
        if (on_progress != NULL && (i % 3U) == 0U) on_progress();
        delay_ms(20U);
    }
    return false;
}

static bool halt_cpu_from_reset(prog_delay_ms_fn delay_ms)
{
    swd_mem_write32(TGT_DEMCR, DEMCR_VC_CORERESET);
    swd_mem_write32(TGT_DHCSR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
    swd_mem_write8(TGT_DSU_STATUSA, (uint8_t)(DSU_STATUSA_BREXT | DSU_STATUSA_CRSTEXT));

    for (uint32_t i = 0; i < 50U; i++) {
        uint32_t dhcsr = 0UL;
        if (swd_mem_read32(TGT_DHCSR, &dhcsr) && ((dhcsr & DHCSR_S_HALT) != 0UL)) {
            return true;
        }
        swd_mem_write32(TGT_DHCSR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
        delay_ms(5U);
    }
    return false;
}

static uint32_t fetch_word_padded(const uint8_t *image, uint32_t image_len, uint32_t offset)
{
    uint32_t word = 0xFFFFFFFFUL;
    for (uint32_t b = 0; b < 4U; b++) {
        if ((offset + b) < image_len) {
            word &= ~(0xFFUL << (b * 8U));
            word |= ((uint32_t)image[offset + b]) << (b * 8U);
        }
    }
    return word;
}

static uint16_t g_last_nvm_status  = 0U;
static uint8_t  g_last_nvm_intflag = 0U;

static bool nvm_wait_ready(const arm_chip_info_t *chip)
{
    for (uint32_t i = 0; i < 10000U; i++) {
        if (chip->ip == NVM_IP_U2802_SEC || chip->ip == NVM_IP_U2802_NS) {
            uint16_t st = 0U;
            if (!swd_mem_read16(chip->nvm_base + 0x18UL, &st)) return false;
            g_last_nvm_status = st;
            if ((st & 0x0004U) != 0U) {
                uint8_t fl = 0U;
                if (!swd_mem_read8(chip->nvm_base + 0x14UL, &fl)) return false;
                g_last_nvm_intflag = fl;
                if ((fl & 0x1EU) != 0U) {
                    swd_mem_write8(chip->nvm_base + 0x14UL, 0x3FU);
                    return false;
                }
                return true;
            }
        } else if (chip->ip == NVM_IP_U2207) {
            uint32_t fl = 0UL;
            if (!swd_mem_read32(chip->nvm_base + 0x14UL, &fl)) return false;
            if ((fl & 0x01UL) != 0UL) {
                uint16_t st = 0U;
                if (!swd_mem_read16(chip->nvm_base + 0x18UL, &st)) return false;
                if ((st & 0x001CU) != 0U) {
                    swd_mem_write16(chip->nvm_base + 0x18UL, 0x001CU);
                    return false;
                }
                return true;
            }
        } else {
            uint16_t st = 0U;
            if (!swd_mem_read16(chip->nvm_base + 0x12UL, &st)) return false;
            if ((st & 0x0001U) != 0U) {
                uint16_t fl = 0U;
                if (!swd_mem_read16(chip->nvm_base + 0x10UL, &fl)) return false;
                if ((fl & 0x007EU) != 0U) {
                    swd_mem_write16(chip->nvm_base + 0x10UL, 0x007EU);
                    return false;
                }
                return true;
            }
        }
    }
    return false;
}

static bool nvm_enable_manual_write(const arm_chip_info_t *chip)
{
    if (chip->ip == NVM_IP_U2802_SEC || chip->ip == NVM_IP_U2802_NS) {
        uint16_t st = 0U, sulck = 0U;
        uint8_t fl = 0U;
        swd_mem_read16(chip->nvm_base + 0x18UL, &st);
        swd_mem_read8(chip->nvm_base + 0x14UL, &fl);
        swd_mem_read16(chip->nvm_base + 0x20UL, &sulck);
        uart_log_puts("[NVM] base=");
        uart_log_hex32(chip->nvm_base);
        uart_log_puts(" ST=");
        uart_log_hex32(st);
        uart_log_puts(" FL=");
        uart_log_hex32(fl);
        uart_log_puts(" SULCK=");
        uart_log_hex32(sulck);
        uart_log_puts("\r\n");

        /* Clear error flags, unlock Secure/NS flash regions (best effort) */
        swd_mem_write8(chip->nvm_base + 0x14UL, 0x3FU);
        swd_mem_write16(chip->nvm_base + 0x20UL, 0xA507U); /* SULCK: BS|AS|DS */
        swd_mem_write16(chip->nvm_base + 0x22UL, 0xA502U); /* NSULCK: ANS */

        /* Match dap_cortex-m23.py: set RWS=15 in CTRLB, MANW=1 in CTRLC */
        uint32_t ctrlb = 0UL;
        if (swd_mem_read32(chip->nvm_base + 0x04UL, &ctrlb)) {
            swd_mem_write32(chip->nvm_base + 0x04UL, (ctrlb & ~0x1EUL) | (15UL << 1));
        }
        return swd_mem_write8(chip->nvm_base + 0x08UL, 0x01U);
    }
    if (chip->ip == NVM_IP_U2207) {
        uint32_t ctrlb = 0UL;
        if (!swd_mem_read32(chip->nvm_base + 0x04UL, &ctrlb)) return false;
        return swd_mem_write32(chip->nvm_base + 0x04UL, ctrlb | (1UL << 7));
    }
    uint16_t ctrla = 0U;
    if (!swd_mem_read16(chip->nvm_base + 0x00UL, &ctrla)) return false;
    return swd_mem_write16(chip->nvm_base + 0x00UL, (uint16_t)(ctrla & ~(0x3U << 4)));
}

static bool nvm_cmd(const arm_chip_info_t *chip, uint16_t cmd_with_key)
{
    if (chip->ip == NVM_IP_U2409) {
        return swd_mem_write16(chip->nvm_base + 0x04UL, cmd_with_key);
    }
    return swd_mem_write16(chip->nvm_base + 0x00UL, cmd_with_key);
}

static bool nvm_set_addr(const arm_chip_info_t *chip, uint32_t byte_addr)
{
    if (chip->ip == NVM_IP_U2409) {
        return swd_mem_write32(chip->nvm_base + 0x14UL, byte_addr);
    }
    if (chip->ip == NVM_IP_U2207) {
        return swd_mem_write32(chip->nvm_base + 0x1CUL, byte_addr >> 1);
    }
    return swd_mem_write32(chip->nvm_base + 0x1CUL, byte_addr);
}

static bool nvm_erase_range(const arm_chip_info_t *chip, uint32_t base, uint32_t len,
                            prog_progress_fn on_progress)
{
    uint32_t end = (len + chip->erase_size - 1UL) & ~(chip->erase_size - 1UL);
    uint16_t er_cmd = (chip->ip == NVM_IP_U2409) ? 0xA501U : 0xA502U;

    for (uint32_t off = 0UL; off < end; off += chip->erase_size) {
        if (!nvm_wait_ready(chip)) return false;
        if (chip->is_u2802) {
            /* Match dap_cortex-m23.py erase_row: dummy write selects row address */
            if (!swd_mem_write32(base + off, 0xFFFFFFFFUL)) return false;
        } else {
            if (!nvm_set_addr(chip, base + off)) return false;
        }
        if (!nvm_cmd(chip, er_cmd) || !nvm_wait_ready(chip)) {
            return false;
        }
        if (on_progress != NULL) on_progress();
    }
    return true;
}

static bool nvm_write_pages(const arm_chip_info_t *chip, uint32_t base,
                            const uint8_t *image, uint32_t image_len,
                            prog_progress_fn on_progress)
{
    uint32_t end = (image_len + chip->page_size - 1UL) & ~(chip->page_size - 1UL);
    uint16_t pbc_cmd = (chip->ip == NVM_IP_U2409) ? 0xA515U : 0xA544U;
    uint16_t wp_cmd  = (chip->ip == NVM_IP_U2409) ? 0xA503U : 0xA504U;

    for (uint32_t off = 0UL; off < end; off += chip->page_size) {
        uint32_t page_addr = base + off;
        if (!nvm_wait_ready(chip) || !nvm_cmd(chip, pbc_cmd) || !nvm_wait_ready(chip)) {
            return false;
        }
        if (chip->is_u2802) {
            if (!swd_mem_write32(chip->nvm_base + 0x1CUL, 0x00000000UL)) return false;
        }
        for (uint32_t w = 0UL; w < chip->page_size; w += 4UL) {
            if (!swd_mem_write32(page_addr + w, fetch_word_padded(image, image_len, off + w))) {
                return false;
            }
        }
        if (!nvm_set_addr(chip, page_addr) || !nvm_cmd(chip, wp_cmd) || !nvm_wait_ready(chip)) {
            return false;
        }
        if (on_progress != NULL) on_progress();
    }
    return true;
}

prog_status_t arm_swd_probe_and_flash(prog_delay_ms_fn delay_ms,
                                      prog_progress_fn on_progress,
                                      target_family_t *detected_out)
{
    uint32_t dpidr = 0UL;
    uint32_t did   = 0UL;
    uint8_t  statusb = 0U;
    arm_chip_info_t chip;

    if (detected_out != NULL) *detected_out = TARGET_NONE;

    if (!swd_reset_extension(delay_ms, &dpidr)) {
        swd_deinit();
        return PROG_ERR_NO_TARGET;
    }

    uart_log_puts("[SWD] DPIDR=");
    uart_log_hex32(dpidr);
    uart_log_puts("\r\n");

    /* PIC32CM GC00 (Polaris DSU + FCW) uses ARM DPIDR 0x6BA02477 */
    if (dpidr == 0x6BA02477UL) {
        return gc00_probe_and_flash(delay_ms, on_progress, detected_out);
    }

    if (!swd_mem_read32(TGT_DSU_DID, &did) || !swd_mem_read8(TGT_DSU_STATUSB, &statusb)) {
        swd_deinit();
        return PROG_ERR_NO_TARGET;
    }

    uart_log_puts("[SWD] DSU.DID=");
    uart_log_hex32(did);
    uart_log_puts(" STATUSB=");
    uart_log_hex32(statusb);
    uart_log_puts("\r\n");

    if (!identify_arm_did(did, &chip)) {
        uart_log_puts("[SWD] Unknown ARM DID\r\n");
        swd_deinit();
        return PROG_ERR_NO_IMAGE;
    }

    if (detected_out != NULL) *detected_out = chip.family;
    print_arm_banner(&chip, did);

    const fw_slot_t *slot = fw_registry_get(chip.family);
    if (slot == NULL || slot->data == NULL || slot->len == 0UL) {
        uart_log_puts("[SWD] No firmware image loaded for this family slot.\r\n");
        swd_deinit();
        return PROG_ERR_NO_IMAGE;
    }

    bool did_chip_erase = false;

    if (chip.is_u2802) {
        /* Step 1: Enter Boot ROM park mode to read real DAL and halt safely */
        uint8_t real_dal = 0U;
        bool parked = brom_enter_park_mode(delay_ms, &real_dal);
        uart_log_puts("[BROM] Real DAL=");
        uart_log_u32(real_dal);
        uart_log_puts("\r\n");

        if (parked && chip.has_dal && real_dal != DSU_DAL_FULL) {
            if (!brom_chip_erase(&chip, delay_ms, on_progress)) {
                swd_deinit();
                return PROG_ERR_ERASE;
            }
            did_chip_erase = true;

            if (!swd_reset_extension(delay_ms, &dpidr)) {
                swd_deinit();
                return PROG_ERR_NO_TARGET;
            }
            real_dal = 0U;
            if (!brom_enter_park_mode(delay_ms, &real_dal) || real_dal != DSU_DAL_FULL) {
                uart_log_puts("[ERR] Post-erase DAL=");
                uart_log_u32(real_dal);
                uart_log_puts("\r\n");
                swd_deinit();
                return PROG_ERR_LOCKED;
            }
        }
        /* Match dap_cortex-m23.py set_nvmctrl_baseaddr() */
        if (chip.has_dal && real_dal == 1U) {
            chip.nvm_base = 0x41004000UL;
        }
    } else {
        if ((statusb & DSU_STATUSB_PROT) != 0U) {
            if (!dsu_chip_erase_std(delay_ms, on_progress)) {
                swd_deinit();
                return PROG_ERR_ERASE;
            }
            did_chip_erase = true;
            if (!swd_reset_extension(delay_ms, &dpidr)) {
                swd_deinit();
                return PROG_ERR_NO_TARGET;
            }
        }
    }

    if (!halt_cpu_from_reset(delay_ms)) {
        uart_log_puts("[ERR] Halt failed\r\n");
        swd_deinit();
        return PROG_ERR_NO_TARGET;
    }
    uart_log_puts("[SWD] CPU halted\r\n");

    if (!nvm_enable_manual_write(&chip)) {
        swd_deinit();
        return PROG_ERR_ERASE;
    }

    if (!did_chip_erase) {
        uart_log_puts("[SWD] Erasing rows/blocks...\r\n");
        if (!nvm_erase_range(&chip, slot->base_addr, slot->len, on_progress)) {
            uart_log_puts("[ERR] Erase failed ST=");
            uart_log_hex32(g_last_nvm_status);
            uart_log_puts(" FL=");
            uart_log_hex32(g_last_nvm_intflag);
            uart_log_puts("\r\n");

            if (chip.is_u2802) {
                /* Fallback: full Boot ROM ChipErase_ALL (clears BOOTPROT/locks) */
                if (!brom_chip_erase(&chip, delay_ms, on_progress) ||
                    !swd_reset_extension(delay_ms, &dpidr)) {
                    swd_deinit();
                    return PROG_ERR_ERASE;
                }
                uint8_t real_dal = 0U;
                if (!brom_enter_park_mode(delay_ms, &real_dal) ||
                    !halt_cpu_from_reset(delay_ms) ||
                    !nvm_enable_manual_write(&chip)) {
                    swd_deinit();
                    return PROG_ERR_ERASE;
                }
                uart_log_puts("[BROM] Fallback erase OK, DAL=");
                uart_log_u32(real_dal);
                uart_log_puts("\r\n");
            } else {
                swd_deinit();
                return PROG_ERR_ERASE;
            }
        }
    }

    uart_log_puts("[SWD] Writing ");
    uart_log_u32(slot->len);
    uart_log_puts(" bytes...\r\n");
    if (!nvm_write_pages(&chip, slot->base_addr, slot->data, slot->len, on_progress)) {
        uart_log_puts("[ERR] Write failed ST=");
        uart_log_hex32(g_last_nvm_status);
        uart_log_puts(" FL=");
        uart_log_hex32(g_last_nvm_intflag);
        uart_log_puts("\r\n");
        swd_deinit();
        return PROG_ERR_WRITE;
    }

    if (chip.ip != NVM_IP_U2409) {
        nvm_cmd(&chip, 0xA546U); /* INVALL cache */
        nvm_wait_ready(&chip);
    }

    uart_log_puts("[SWD] Verifying...\r\n");
    uint32_t verify_end = (slot->len + 3UL) & ~3UL;
    for (uint32_t off = 0UL; off < verify_end; off += 4UL) {
        uint32_t expected = fetch_word_padded(slot->data, slot->len, off);
        uint32_t actual = 0UL;
        if (!swd_mem_read32(slot->base_addr + off, &actual) || actual != expected) {
            uart_log_puts("[ERR] Verify mismatch at ");
            uart_log_hex32(slot->base_addr + off);
            uart_log_puts(" exp=");
            uart_log_hex32(expected);
            uart_log_puts(" got=");
            uart_log_hex32(actual);
            uart_log_puts("\r\n");
            swd_deinit();
            return PROG_ERR_VERIFY;
        }
        if (on_progress != NULL && (off & 0x3FUL) == 0UL) on_progress();
    }

    swd_mem_write32(TGT_DEMCR, 0x00000000UL);
    swd_mem_write32(TGT_DHCSR, DHCSR_DBGKEY);
    swd_deinit();

    swd_rst_assert(true);
    delay_ms(20U);
    swd_rst_assert(false);

    uart_log_puts("[DONE] SWD target programmed & running!\r\n");
    return PROG_OK;
}
