/*
 * PIC32CM5112GC00048 (Polaris DSU + FCW) Standalone SWD Programmer
 *
 * Verified directly from PIC32CM-GC00_DFP v1.0.27 scripts/dap_cortex-m23.py:
 *   - DPIDR      : 0x6BA02477 (SWCLK=PC08, SWDIO=PC07, RESET_N=pin30)
 *   - DSU        : 0x44000000 (STATUSA=+0x104, STATUSB=+0x108, BCC0=+0x110,
 *                              BCC1=+0x114, DID=+0x120, DAL=+0x124)
 *   - FCW        : 0x44004000 (CTRLOP=+0x04, INTFLAG=+0x14, STATUS=+0x1C,
 *                              KEY=+0x20, ADDR=+0x24, SRC=+0x28,
 *                              LBWP=+0x70, UBWP=+0x74)
 *   - FCW keys   : WRKEY=0x91C32C01, CFGKEY=0x91C32C04
 *   - FCW ops    : 0x04 = Erase 4 KB Page, 0x03 = Write 1 KB Row from SRAM 0x20000000
 *   - Flash maps : BFM = 0x08000000 (vector table), PFM = 0x0C000000 (code)
 */

#include <stddef.h>
#include "gc00_prog.h"
#include "board_pins.h"
#include "swd.h"
#include "uart_log.h"
#include "fw_slots/fw_pic32cm_gc.h"

/* Polaris DSU */
#define GC_DSU_STATUSA      (0x44000104UL)
#define GC_DSU_STATUSB      (0x44000108UL)
#define GC_DSU_BCC0         (0x44000110UL)
#define GC_DSU_BCC1         (0x44000114UL)
#define GC_DSU_DID          (0x44000120UL)
#define GC_DSU_DAL          (0x44000124UL)
#define GC_CRSTEXT_BIT      (0x00000100UL)
#define GC_BREXT_BIT        (0x00010000UL)
#define GC_BCCD1_BIT        (0x00000002UL)
#define GC_BROM_CMD_EXIT    (0x444247AAUL)
#define GC_BROM_BOOTOK      (0x00000004UL)

/* FCW flash controller */
#define GC_FCW_CTRLOP       (0x44004004UL)
#define GC_FCW_INTFLAG      (0x44004014UL)
#define GC_FCW_STATUS       (0x4400401CUL)
#define GC_FCW_KEY          (0x44004020UL)
#define GC_FCW_ADDR         (0x44004024UL)
#define GC_FCW_SRC          (0x44004028UL)
#define GC_FCW_LBWP         (0x44004070UL)
#define GC_FCW_UBWP         (0x44004074UL)
#define GC_FCW_INTFLAG_CLR  (0x000031FFUL)
#define GC_FCW_ERR_MSK      (0x00002140UL)  /* WRERR | HTDPGM | OPERR */
#define GC_FCW_KEY_WR       (0x91C32C01UL)
#define GC_FCW_KEY_CFG      (0x91C32C04UL)
#define GC_FCW_OP_ERASE_PG  (0x00000004UL)
#define GC_FCW_OP_WRITE_ROW (0x00000003UL)
#define GC_RAM_BUFFER       (0x20000000UL)
#define GC_ROW_SIZE         (1024UL)

/* Cortex-M23 Debug */
#define GC_DHCSR            (0xE000EDF0UL)
#define GC_DHCSR_HALT       (0xA05F0003UL)
#define GC_DHCSR_RUN        (0xA05F0000UL)

static uint32_t fetch_word(const uint8_t *buf, uint32_t len, uint32_t off)
{
    uint32_t w = 0xFFFFFFFFUL;
    for (uint32_t b = 0; b < 4U; b++) {
        if ((off + b) < len) {
            w &= ~(0xFFUL << (b * 8U));
            w |= ((uint32_t)buf[off + b]) << (b * 8U);
        }
    }
    return w;
}

/* Official PIC32CM-GC00 3-pulse SWCLK reset extension */
static bool gc_reset_extension(prog_delay_ms_fn delay_ms, uint32_t *dpidr_out)
{
    swd_init();
    swd_rst_assert(true);
    delay_ms(5U);

    /* 3 SWCLK pulses while RESET_N is LOW */
    PORTA_SEC.PORT_OUTCLR = SWCLK_MSK; delay_ms(1U);
    for (uint8_t i = 0; i < 3U; i++) {
        PORTA_SEC.PORT_OUTSET = SWCLK_MSK; delay_ms(1U);
        PORTA_SEC.PORT_OUTCLR = SWCLK_MSK; delay_ms(1U);
    }

    swd_rst_assert(false);
    delay_ms(10U);
    swd_jtag_to_swd();
    return swd_debug_powerup(dpidr_out);
}

static bool gc_fcw_wait(prog_delay_ms_fn delay_ms)
{
    for (uint32_t i = 0; i < 50U; i++) {
        delay_ms(5U);
        uint32_t st = 0UL;
        if (!swd_mem_read32(GC_FCW_STATUS, &st)) return false;
        if ((st & 0x01UL) == 0UL) {
            uint32_t fl = 0UL;
            if (!swd_mem_read32(GC_FCW_INTFLAG, &fl)) return false;
            if ((fl & GC_FCW_ERR_MSK) != 0UL) {
                uart_log_puts("[GC] FCW INTFLAG=");
                uart_log_hex32(fl);
                uart_log_puts("\r\n");
                swd_mem_write32(GC_FCW_INTFLAG, GC_FCW_INTFLAG_CLR);
                return false;
            }
            return true;
        }
    }
    return false;
}

static bool gc_erase_4k(uint32_t addr, prog_delay_ms_fn delay_ms)
{
    swd_mem_write32(GC_FCW_INTFLAG, GC_FCW_INTFLAG_CLR);
    swd_mem_write32(GC_FCW_KEY, GC_FCW_KEY_CFG);
    swd_mem_write32(GC_FCW_LBWP, 0x00000000UL);
    swd_mem_write32(GC_FCW_INTFLAG, GC_FCW_INTFLAG_CLR);
    swd_mem_write32(GC_FCW_KEY, GC_FCW_KEY_CFG);
    swd_mem_write32(GC_FCW_UBWP, 0x00000000UL);

    swd_mem_write32(GC_FCW_ADDR, addr);
    swd_mem_write32(GC_FCW_KEY, GC_FCW_KEY_WR);
    if (!swd_mem_write32(GC_FCW_CTRLOP, GC_FCW_OP_ERASE_PG)) {
        return false;
    }
    return gc_fcw_wait(delay_ms);
}

static bool gc_write_verify_region(uint32_t addr, const uint8_t *data, uint32_t len,
                                   prog_delay_ms_fn delay_ms, prog_progress_fn on_progress)
{
    /* Load 1 KB row into SRAM buffer @ 0x20000000 */
    for (uint32_t off = 0UL; off < GC_ROW_SIZE; off += 4UL) {
        if (!swd_mem_write32(GC_RAM_BUFFER + off, fetch_word(data, len, off))) {
            return false;
        }
    }

    swd_mem_write32(GC_FCW_INTFLAG, GC_FCW_INTFLAG_CLR);
    swd_mem_write32(GC_FCW_ADDR, addr);
    swd_mem_write32(GC_FCW_SRC, GC_RAM_BUFFER);
    swd_mem_write32(GC_FCW_KEY, GC_FCW_KEY_WR);
    if (!swd_mem_write32(GC_FCW_CTRLOP, GC_FCW_OP_WRITE_ROW) || !gc_fcw_wait(delay_ms)) {
        return false;
    }
    if (on_progress != NULL) on_progress();

    /* Verify written words */
    uint32_t vlen = (len + 3UL) & ~3UL;
    for (uint32_t off = 0UL; off < vlen; off += 4UL) {
        uint32_t exp = fetch_word(data, len, off);
        uint32_t act = 0UL;
        if (!swd_mem_read32(addr + off, &act) || act != exp) {
            uart_log_puts("[GC] Verify fail @ ");
            uart_log_hex32(addr + off);
            uart_log_puts(" exp=");
            uart_log_hex32(exp);
            uart_log_puts(" got=");
            uart_log_hex32(act);
            uart_log_puts("\r\n");
            return false;
        }
    }
    return true;
}

prog_status_t gc00_probe_and_flash(prog_delay_ms_fn delay_ms,
                                   prog_progress_fn on_progress,
                                   target_family_t *detected_out)
{
    uint32_t dpidr = 0UL;
    uint32_t sa = 0UL, sb = 0UL, did = 0UL;
    uint8_t  dal = 0U;

    if (detected_out != NULL) *detected_out = TARGET_NONE;

    uart_log_puts("[GC] Reset extension (3x SWCLK)...\r\n");
    if (!gc_reset_extension(delay_ms, &dpidr)) {
        uart_log_puts("[GC] Reconnect failed\r\n");
        swd_deinit();
        return PROG_ERR_NO_TARGET;
    }

    if (!swd_mem_read32(GC_DSU_STATUSA, &sa)) {
        uart_log_puts("[GC] Cannot read Polaris DSU\r\n");
        swd_deinit();
        return PROG_ERR_NO_TARGET;
    }
    uart_log_puts("[GC] STATUSA=");
    uart_log_hex32(sa);
    uart_log_puts("\r\n");

    if ((sa & GC_CRSTEXT_BIT) != 0UL) {
        swd_mem_write32(GC_DSU_STATUSA, GC_CRSTEXT_BIT);
        delay_ms(10U);
        swd_mem_write32(GC_DSU_BCC0, GC_BROM_CMD_EXIT);
        delay_ms(100U);
        if (swd_mem_read32(GC_DSU_STATUSB, &sb) && ((sb & GC_BCCD1_BIT) != 0UL)) {
            uint32_t msg = 0UL;
            swd_mem_read32(GC_DSU_BCC1, &msg);
            uart_log_puts("[GC] BootROM msg=");
            uart_log_hex32(msg);
            uart_log_puts("\r\n");
        }
    }

    swd_mem_write32(GC_DHCSR, GC_DHCSR_HALT);
    swd_mem_read32(GC_DSU_DID, &did);
    swd_mem_read8(GC_DSU_DAL, &dal);
    dal &= 0x03U;

    uart_log_puts("[GC] DSU.DID=");
    uart_log_hex32(did);
    uart_log_puts(" DAL=");
    uart_log_u32(dal);
    uart_log_puts("\r\n");

    if (detected_out != NULL) *detected_out = TARGET_PIC32CM_GC;
    uart_log_puts("\r\n----------------------------------------------\r\n");
    uart_log_puts(" CONNECTED BOARD : PIC32CM GC00 Curiosity Nano+ Touch\r\n");
    uart_log_puts(" MCU             : PIC32CM5112GC00048\r\n");
    uart_log_puts(" PROTOCOL        : ARM SWD (Polaris DSU + FCW)\r\n");
    uart_log_puts(" FLASH IMAGE     : PD07 LED blink (500 ms)\r\n");
    uart_log_puts(" DSU.DID         : ");
    uart_log_hex32(did);
    uart_log_puts("\r\n----------------------------------------------\r\n");

    /* Clear BREXT so CPU enters clean halted debug state */
    swd_mem_write32(GC_DSU_STATUSA, GC_BREXT_BIT);
    delay_ms(5U);

    if (dal == 0U) {
        uart_log_puts("[GC] ERR: Device is locked (DAL=0). Unlock requires HMAC-SHA256 key.\r\n");
        swd_deinit();
        return PROG_ERR_LOCKED;
    }

    uart_log_puts("[GC] Erasing BFM (0x08000000) & PFM (0x0C000000)...\r\n");
    if (!gc_erase_4k(FW_GC00_BFM_ADDR, delay_ms) || !gc_erase_4k(FW_GC00_PFM_ADDR, delay_ms)) {
        uart_log_puts("[GC] ERR: FCW erase failed\r\n");
        swd_deinit();
        return PROG_ERR_ERASE;
    }

    uart_log_puts("[GC] Writing & verifying BFM (620 B) + PFM (584 B)...\r\n");
    if (!gc_write_verify_region(FW_GC00_BFM_ADDR, fw_gc00_bfm, FW_GC00_BFM_LEN, delay_ms, on_progress) ||
        !gc_write_verify_region(FW_GC00_PFM_ADDR, fw_gc00_pfm, FW_GC00_PFM_LEN, delay_ms, on_progress)) {
        swd_deinit();
        return PROG_ERR_WRITE;
    }

    swd_mem_write32(GC_DHCSR, GC_DHCSR_RUN);
    swd_deinit();

    swd_rst_assert(true);
    delay_ms(20U);
    swd_rst_assert(false);

    uart_log_puts("[DONE] PIC32CM GC00 programmed & PD07 blinking 500ms!\r\n");
    return PROG_OK;
}
