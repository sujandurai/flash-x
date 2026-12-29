/*
 * Modern 8-bit PIC ICSP LVP Programmer (PIC16F1xxxx & PIC18FxxQxx, 3.3 V)
 *
 * Uses the unified target pins:
 *   PA03 -> MCLR (active LOW during LVP session)
 *   PA04 -> PGEC / ICSPCLK
 *   PA05 <-> PGED / ICSPDAT
 *
 * Protocol (Microchip 8-bit modern ICSP, MSB-first):
 *   - Entry key: 0x4D434850 ("MCHP") clocked MSB-first while MCLR is LOW
 *   - Commands (8-bit MSB-first) + 24-bit payload (start=0, 22 data, stop=0):
 *       0x80 : Load PC Address
 *       0x18 : Bulk Erase Memory
 *       0xE0 : Program Data & Increment PC
 *       0xFE : Read Data from NVM & Increment PC
 */

#include <stddef.h>
#include "icsp_lvp.h"
#include "board_pins.h"
#include "fw_registry.h"
#include "uart_log.h"

#define ICSP_LVP_KEY            (0x4D434850UL)  /* "MCHP" */
#define ICSP_CMD_LOAD_PC        (0x80U)
#define ICSP_CMD_BULK_ERASE     (0x18U)
#define ICSP_CMD_PROG_INC       (0xE0U)
#define ICSP_CMD_READ_INC       (0xFEU)

#define PIC18Q_DEVID_ADDR       (0x3FFFFEUL)
#define PIC16F1_DEVID_ADDR      (0x008006UL)

static inline void icsp_delay_us(void)
{
    /* ~1 us half-period at 16 MHz */
    for (volatile uint32_t i = 0; i < 4U; i++) {
        __NOP();
    }
}

static inline void pgc_high(void) { PORTA_SEC.PORT_OUTSET = SWCLK_MSK; }
static inline void pgc_low(void)  { PORTA_SEC.PORT_OUTCLR = SWCLK_MSK; }
static inline void pgd_out(void)  { PORTA_SEC.PORT_DIRSET = SWDIO_MSK; }
static inline void pgd_in(void)   { PORTA_SEC.PORT_DIRCLR = SWDIO_MSK; }
static inline void pgd_set(bool h)
{
    if (h) PORTA_SEC.PORT_OUTSET = SWDIO_MSK;
    else   PORTA_SEC.PORT_OUTCLR = SWDIO_MSK;
}
static inline bool pgd_get(void)
{
    return (PORTA_SEC.PORT_IN & SWDIO_MSK) != 0UL;
}

static void icsp_pins_init(void)
{
    PORTA_SEC.PORT_PINCFG[TGT_RST_PIN] = 0x00U;
    PORTA_SEC.PORT_PINCFG[SWCLK_PIN]   = 0x00U;
    PORTA_SEC.PORT_PINCFG[SWDIO_PIN]   = PORT_PINCFG_INEN_Msk;

    pgc_low();
    pgd_set(false);
    PORTA_SEC.PORT_DIRSET = SWCLK_MSK | SWDIO_MSK;

    /* Assert MCLR LOW */
    PORTA_SEC.PORT_OUTCLR = TGT_RST_MSK;
    PORTA_SEC.PORT_DIRSET = TGT_RST_MSK;
}

static void icsp_pins_deinit(void)
{
    PORTA_SEC.PORT_DIRCLR = SWCLK_MSK | SWDIO_MSK | TGT_RST_MSK;
    PORTA_SEC.PORT_OUTCLR = SWCLK_MSK | SWDIO_MSK | TGT_RST_MSK;
    PORTA_SEC.PORT_PINCFG[TGT_RST_PIN] = 0x00U;
    PORTA_SEC.PORT_PINCFG[SWCLK_PIN]   = 0x00U;
    PORTA_SEC.PORT_PINCFG[SWDIO_PIN]   = 0x00U;
}

static void icsp_write_bit(uint8_t bit)
{
    pgd_set(bit != 0U);
    pgc_high();
    icsp_delay_us();
    pgc_low(); /* Target latches on falling edge */
    icsp_delay_us();
}

static uint8_t icsp_read_bit(void)
{
    pgc_high();
    icsp_delay_us();
    uint8_t bit = pgd_get() ? 1U : 0U;
    pgc_low();
    icsp_delay_us();
    return bit;
}

static void icsp_send_cmd(uint8_t cmd)
{
    pgd_out();
    for (int8_t i = 7; i >= 0; i--) {
        icsp_write_bit((cmd >> i) & 1U);
    }
    icsp_delay_us();
    icsp_delay_us();
}

static void icsp_send_payload22(uint32_t data22)
{
    uint32_t frame = (data22 & 0x3FFFFFUL) << 1; /* start=0, 22 data, stop=0 */
    pgd_out();
    for (int8_t i = 23; i >= 0; i--) {
        icsp_write_bit((uint8_t)((frame >> i) & 1UL));
    }
    icsp_delay_us();
}

static uint32_t icsp_read_payload22(void)
{
    uint32_t frame = 0UL;
    pgd_in();
    for (int8_t i = 23; i >= 0; i--) {
        frame = (frame << 1) | icsp_read_bit();
    }
    pgd_out();
    return (frame >> 1) & 0x3FFFFFUL;
}

static void icsp_enter_lvp(prog_delay_ms_fn delay_ms)
{
    icsp_pins_init();
    delay_ms(5U);
    for (int8_t i = 31; i >= 0; i--) {
        icsp_write_bit((uint8_t)((ICSP_LVP_KEY >> i) & 1UL));
    }
    delay_ms(5U);
}

static void icsp_load_pc(uint32_t addr)
{
    icsp_send_cmd(ICSP_CMD_LOAD_PC);
    icsp_send_payload22(addr);
}

static uint16_t icsp_read_word(void)
{
    icsp_send_cmd(ICSP_CMD_READ_INC);
    return (uint16_t)(icsp_read_payload22() & 0xFFFFUL);
}

static void icsp_program_word(uint16_t word, prog_delay_ms_fn delay_ms)
{
    icsp_send_cmd(ICSP_CMD_PROG_INC);
    icsp_send_payload22(word);
    delay_ms(5U); /* Safe programming time across PIC16F1 & PIC18F Qxx */
}

static void icsp_bulk_erase(prog_delay_ms_fn delay_ms)
{
    icsp_load_pc(0x000000UL);
    icsp_send_cmd(ICSP_CMD_BULK_ERASE);
    icsp_send_payload22(0x00001FUL); /* Enable erase of all memory regions */
    delay_ms(15U);
}

prog_status_t icsp_lvp_probe_and_flash(prog_delay_ms_fn delay_ms,
                                       prog_progress_fn on_progress,
                                       target_family_t *detected_out)
{
    if (detected_out != NULL) *detected_out = TARGET_NONE;

    icsp_enter_lvp(delay_ms);

    /* Read-only probe: check PIC18F Qxx Device ID first (0x3FFFFE) */
    icsp_load_pc(PIC18Q_DEVID_ADDR);
    uint16_t id18 = icsp_read_word();

    target_family_t fam = TARGET_NONE;
    uint16_t devid = 0U;

    if (id18 != 0x0000U && id18 != 0xFFFFU && (id18 & 0xFF00U) != 0xFF00U) {
        fam = TARGET_PIC18F_Q;
        devid = id18;
    } else {
        /* Read-only probe: check PIC16F1xxxx Device ID (0x8006, 14-bit word) */
        icsp_load_pc(PIC16F1_DEVID_ADDR);
        uint16_t id16 = (uint16_t)(icsp_read_word() & 0x3FFFU);
        if (id16 != 0x0000U && id16 != 0x3FFFU) {
            fam = TARGET_PIC16F1;
            devid = id16;
        }
    }

    if (fam == TARGET_NONE) {
        icsp_pins_deinit();
        return PROG_ERR_NO_TARGET;
    }

    if (detected_out != NULL) *detected_out = fam;
    uart_log_puts("\r\n----------------------------------------------\r\n");
    uart_log_puts(" CONNECTED BOARD : ");
    uart_log_puts((fam == TARGET_PIC18F_Q) ? "PIC18F Qxx Curiosity Nano\r\n" : "PIC16F1xxxx Curiosity Nano\r\n");
    uart_log_puts(" PROTOCOL        : PIC ICSP LVP (3.3 V)\r\n");
    uart_log_puts(" DEVID           : ");
    uart_log_hex32(devid);
    uart_log_puts("\r\n----------------------------------------------\r\n");

    const fw_slot_t *slot = fw_registry_get(fam);
    if (slot == NULL || slot->data == NULL || slot->len == 0UL) {
        uart_log_puts("[ICSP] No firmware image loaded for this PIC slot.\r\n");
        icsp_pins_deinit();
        return PROG_ERR_NO_IMAGE;
    }

    /* Bulk erase */
    uart_log_puts("[ICSP] Bulk erasing...\r\n");
    icsp_bulk_erase(delay_ms);

    /* Program 16-bit little-endian words (mask to 14-bit for PIC16F1) */
    uint16_t word_mask = (fam == TARGET_PIC16F1) ? 0x3FFFU : 0xFFFFU;
    icsp_load_pc(slot->base_addr);

    for (uint32_t off = 0UL; off < slot->len; off += 2UL) {
        uint8_t lo = slot->data[off];
        uint8_t hi = ((off + 1UL) < slot->len) ? slot->data[off + 1UL] : 0xFFU;
        uint16_t w = (uint16_t)(((uint16_t)lo | ((uint16_t)hi << 8)) & word_mask);
        icsp_program_word(w, delay_ms);
        if (on_progress != NULL && (off & 0x1FUL) == 0UL) {
            on_progress();
        }
    }

    /* Verify word-by-word */
    uart_log_puts("[ICSP] Verifying...\r\n");
    icsp_load_pc(slot->base_addr);
    for (uint32_t off = 0UL; off < slot->len; off += 2UL) {
        uint8_t lo = slot->data[off];
        uint8_t hi = ((off + 1UL) < slot->len) ? slot->data[off + 1UL] : 0xFFU;
        uint16_t expected = (uint16_t)(((uint16_t)lo | ((uint16_t)hi << 8)) & word_mask);
        uint16_t actual   = (uint16_t)(icsp_read_word() & word_mask);
        if (actual != expected) {
            uart_log_puts("[ERR] ICSP verify mismatch at ");
            uart_log_hex32(slot->base_addr + off);
            uart_log_puts("\r\n");
            icsp_pins_deinit();
            return PROG_ERR_VERIFY;
        }
        if (on_progress != NULL && (off & 0x1FUL) == 0UL) {
            on_progress();
        }
    }

    icsp_pins_deinit();
    uart_log_puts("[DONE] PIC ICSP LVP target programmed & running!\r\n");
    return PROG_OK;
}
