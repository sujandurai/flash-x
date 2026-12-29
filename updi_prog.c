/*
 * Modern AVR UPDI Single-Wire Programmer (PA05, half-duplex 8E2 @ 57600 baud)
 *
 * Uses SysTick free-running down-counter at 16 MHz (~278 cycles/bit) for
 * crisp, optimization-independent bit timing over jumper wires.
 *
 * Verified register/command values from ATmega_DFP, ATtiny_DFP, AVR-Dx_DFP:
 *   tinyAVR / megaAVR-0 NVMCTRL (0x1000): STATUS=0x1002, ERWP=0x03, CHIPERASE=0x05
 *   AVR-DA/DB/DD/EA    NVMCTRL (0x1000): STATUS=0x1002, FLWR=0x02, FLPER=0x08
 */

#include <stddef.h>
#include <string.h>
#include "updi_prog.h"
#include "board_pins.h"
#include "fw_registry.h"
#include "uart_log.h"

#define UPDI_PIN            SWDIO_PIN
#define UPDI_MSK            SWDIO_MSK

/* 57600 baud at 16 MHz -> 277.7 cycles/bit */
#define UPDI_BAUD           (57600UL)
#define UPDI_BIT_CYCLES     (HOST_CPU_HZ / UPDI_BAUD)

/* UPDI opcodes */
#define UPDI_SYNCH          (0x55U)
#define UPDI_ACK            (0x40U)
#define UPDI_LDS_A16_D8     (0x04U)
#define UPDI_STS_A16_D8     (0x44U)
#define UPDI_ST_PTR_INC_D8  (0x64U)
#define UPDI_LD_PTR_INC_D8  (0x24U)
#define UPDI_ST_PTR16       (0x69U)
#define UPDI_ST_PTR24       (0x6AU)
#define UPDI_LDCS(reg)      ((uint8_t)(0x80U | ((reg) & 0x0FU)))
#define UPDI_STCS(reg)      ((uint8_t)(0xC0U | ((reg) & 0x0FU)))
#define UPDI_KEY_64         (0xE0U)
#define UPDI_KEY_SIB_16     (0xE5U)
#define UPDI_REPEAT_BYTE    (0xA0U)

/* UPDI CS registers */
#define UPDI_CS_CTRLA       (0x02U)
#define UPDI_CS_CTRLB       (0x03U)
#define UPDI_CS_ASI_KEY_ST  (0x07U)
#define UPDI_CS_ASI_RST_REQ (0x08U)
#define UPDI_CS_ASI_SYS_ST  (0x0BU)

#define UPDI_RST_REQ_SIG    (0x59U)
#define UPDI_CTRLB_CCDETDIS (0x08U)
#define UPDI_CTRLB_UPDIDIS  (0x04U)

/* AVR NVMCTRL registers */
#define AVR_NVMCTRL_CTRLA   (0x1000U)
#define AVR_NVMCTRL_STATUS  (0x1002U)
#define AVR_V0_CMD_ERWP     (0x03U)
#define AVR_V2_CMD_NONE     (0x00U)
#define AVR_V2_CMD_FLWR     (0x02U)

/* Reversed 8-byte UPDI keys */
static const uint8_t KEY_NVMPROG[8]  = { ' ', 'g', 'o', 'r', 'P', 'M', 'V', 'N' };
static const uint8_t KEY_NVMERASE[8] = { 'e', 's', 'a', 'r', 'E', 'M', 'V', 'N' };

static inline void updi_line_init_idle(void)
{
    /* Enable input buffer + pull-up, open-drain release (High-Z with pull-up) */
    PORTA_SEC.PORT_OUTSET = UPDI_MSK;
    PORTA_SEC.PORT_DIRCLR = UPDI_MSK;
    PORTA_SEC.PORT_PINCFG[UPDI_PIN] = PORT_PINCFG_INEN_Msk | PORT_PINCFG_PULLEN_Msk;
}

static inline void updi_line_deinit(void)
{
    PORTA_SEC.PORT_DIRCLR = UPDI_MSK;
    PORTA_SEC.PORT_OUTCLR = UPDI_MSK;
    PORTA_SEC.PORT_PINCFG[UPDI_PIN] = 0x00U;
}

static inline void updi_drive_low(void)
{
    PORTA_SEC.PORT_OUTCLR = UPDI_MSK;
    PORTA_SEC.PORT_DIRSET = UPDI_MSK;
}

static inline void updi_drive_high(void)
{
    PORTA_SEC.PORT_OUTSET = UPDI_MSK;
    PORTA_SEC.PORT_DIRSET = UPDI_MSK;
}

static inline void updi_release(void)
{
    PORTA_SEC.PORT_DIRCLR = UPDI_MSK;
    PORTA_SEC.PORT_OUTSET = UPDI_MSK;
}

static inline bool updi_read_pin(void)
{
    return (PORTA_SEC.PORT_IN & UPDI_MSK) != 0UL;
}

static void updi_wait_cycles(uint32_t cycles)
{
    SysTick->LOAD = (cycles > 1UL) ? (cycles - 1UL) : 1UL;
    SysTick->VAL  = 0UL;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    while ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) == 0UL) {
    }
    SysTick->CTRL = 0UL;
}

static void updi_send_byte(uint8_t b)
{
    uint8_t parity = 0U;

    /* Start bit (LOW) */
    updi_drive_low();
    updi_wait_cycles(UPDI_BIT_CYCLES);

    /* 8 data bits LSB first */
    for (uint8_t i = 0; i < 8U; i++) {
        if ((b & 1U) != 0U) {
            updi_drive_high();
            parity ^= 1U;
        } else {
            updi_drive_low();
        }
        b >>= 1;
        updi_wait_cycles(UPDI_BIT_CYCLES);
    }

    /* Even parity bit */
    if (parity != 0U) {
        updi_drive_high();
    } else {
        updi_drive_low();
    }
    updi_wait_cycles(UPDI_BIT_CYCLES);

    /* 2 stop bits (HIGH) then release line */
    updi_drive_high();
    updi_wait_cycles(UPDI_BIT_CYCLES * 2U);
    updi_release();
}

static bool updi_recv_byte(uint8_t *out)
{
    updi_release();

    /* Wait for start bit falling edge (timeout ~5 ms) */
    uint32_t timeout = 25000UL;
    while (updi_read_pin()) {
        if (--timeout == 0UL) {
            return false;
        }
    }

    /* Sample middle of bit 0 (1.5 bit periods after start edge) */
    updi_wait_cycles(UPDI_BIT_CYCLES + (UPDI_BIT_CYCLES / 2U));

    uint8_t val = 0U;
    uint8_t parity = 0U;
    for (uint8_t i = 0; i < 8U; i++) {
        if (updi_read_pin()) {
            val |= (uint8_t)(1U << i);
            parity ^= 1U;
        }
        updi_wait_cycles(UPDI_BIT_CYCLES);
    }

    /* Verify even parity bit */
    uint8_t rx_par = updi_read_pin() ? 1U : 0U;
    updi_wait_cycles(UPDI_BIT_CYCLES * 2U); /* Wait through stop bits */

    if (rx_par != parity) {
        return false;
    }
    *out = val;
    return true;
}

static void updi_send_break(prog_delay_ms_fn delay_ms)
{
    updi_drive_low();
    delay_ms(26U); /* >24.6 ms double-break guarantees UPDI reset */
    updi_release();
    delay_ms(2U);
}

static bool updi_ldcs(uint8_t reg, uint8_t *val)
{
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_LDCS(reg));
    return updi_recv_byte(val);
}

static void updi_stcs(uint8_t reg, uint8_t val)
{
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_STCS(reg));
    updi_send_byte(val);
}

static void updi_send_key(const uint8_t key[8])
{
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_KEY_64);
    for (uint8_t i = 0; i < 8U; i++) {
        updi_send_byte(key[i]);
    }
}

static bool updi_read_sib(uint8_t sib[16])
{
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_KEY_SIB_16);
    for (uint8_t i = 0; i < 16U; i++) {
        if (!updi_recv_byte(&sib[i])) {
            return false;
        }
    }
    return true;
}

static bool updi_lds8(uint16_t addr, uint8_t *val)
{
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_LDS_A16_D8);
    updi_send_byte((uint8_t)(addr & 0xFFU));
    updi_send_byte((uint8_t)(addr >> 8));
    return updi_recv_byte(val);
}

static bool updi_sts8(uint16_t addr, uint8_t val)
{
    uint8_t ack = 0U;
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_STS_A16_D8);
    updi_send_byte((uint8_t)(addr & 0xFFU));
    updi_send_byte((uint8_t)(addr >> 8));
    if (!updi_recv_byte(&ack) || ack != UPDI_ACK) return false;
    updi_send_byte(val);
    return updi_recv_byte(&ack) && ack == UPDI_ACK;
}

static bool updi_set_ptr16(uint16_t addr)
{
    uint8_t ack = 0U;
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_ST_PTR16);
    updi_send_byte((uint8_t)(addr & 0xFFU));
    updi_send_byte((uint8_t)(addr >> 8));
    return updi_recv_byte(&ack) && ack == UPDI_ACK;
}

static bool updi_set_ptr24(uint32_t addr)
{
    uint8_t ack = 0U;
    updi_send_byte(UPDI_SYNCH);
    updi_send_byte(UPDI_ST_PTR24);
    updi_send_byte((uint8_t)(addr & 0xFFU));
    updi_send_byte((uint8_t)((addr >> 8) & 0xFFU));
    updi_send_byte((uint8_t)((addr >> 16) & 0xFFU));
    return updi_recv_byte(&ack) && ack == UPDI_ACK;
}

static bool updi_nvm_wait_ready(prog_delay_ms_fn delay_ms)
{
    for (uint32_t i = 0; i < 100U; i++) {
        uint8_t st = 0U;
        if (updi_lds8(AVR_NVMCTRL_STATUS, &st) && ((st & 0x03U) == 0U)) {
            return true;
        }
        delay_ms(2U);
    }
    return false;
}

static bool updi_enter_nvmprog(prog_delay_ms_fn delay_ms)
{
    updi_stcs(UPDI_CS_CTRLB, UPDI_CTRLB_CCDETDIS);
    updi_stcs(UPDI_CS_CTRLA, 0x01U); /* GTVAL = 2 cycles */

    updi_send_key(KEY_NVMPROG);
    updi_stcs(UPDI_CS_ASI_RST_REQ, UPDI_RST_REQ_SIG);
    updi_stcs(UPDI_CS_ASI_RST_REQ, 0x00U);

    for (uint32_t i = 0; i < 50U; i++) {
        uint8_t sys = 0U;
        if (updi_ldcs(UPDI_CS_ASI_SYS_ST, &sys) && ((sys & 0x08U) != 0U)) {
            return true;
        }
        delay_ms(5U);
    }
    return false;
}

static bool updi_chip_erase(prog_delay_ms_fn delay_ms)
{
    uart_log_puts("[UPDI] Running NVMErase chip erase...\r\n");
    updi_send_key(KEY_NVMERASE);
    updi_stcs(UPDI_CS_ASI_RST_REQ, UPDI_RST_REQ_SIG);
    updi_stcs(UPDI_CS_ASI_RST_REQ, 0x00U);
    delay_ms(100U);

    for (uint32_t i = 0; i < 50U; i++) {
        uint8_t sys = 0U;
        if (updi_ldcs(UPDI_CS_ASI_SYS_ST, &sys) && ((sys & 0x01U) == 0U)) {
            return true;
        }
        delay_ms(10U);
    }
    return false;
}

static bool updi_write_block(const uint8_t *data, uint32_t len)
{
    uint8_t ack = 0U;
    for (uint32_t i = 0; i < len; i++) {
        updi_send_byte(UPDI_SYNCH);
        updi_send_byte(UPDI_ST_PTR_INC_D8);
        updi_send_byte(data[i]);
        if (!updi_recv_byte(&ack) || ack != UPDI_ACK) {
            return false;
        }
    }
    return true;
}

static bool updi_read_block(uint8_t *out, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        updi_send_byte(UPDI_SYNCH);
        updi_send_byte(UPDI_LD_PTR_INC_D8);
        if (!updi_recv_byte(&out[i])) {
            return false;
        }
    }
    return true;
}

static void updi_exit(void)
{
    updi_stcs(UPDI_CS_ASI_RST_REQ, UPDI_RST_REQ_SIG);
    updi_stcs(UPDI_CS_ASI_RST_REQ, 0x00U);
    updi_stcs(UPDI_CS_CTRLB, UPDI_CTRLB_UPDIDIS);
    updi_line_deinit();
}

prog_status_t updi_probe_and_flash(prog_delay_ms_fn delay_ms,
                                   prog_progress_fn on_progress,
                                   target_family_t *detected_out)
{
    uint8_t sib[16];
    memset(sib, 0, sizeof(sib));
    if (detected_out != NULL) *detected_out = TARGET_NONE;

    /* Ensure SWCLK/RESET are High-Z while probing single-wire UPDI on PA05 */
    PORTA_SEC.PORT_DIRCLR = SWCLK_MSK | TGT_RST_MSK;
    updi_line_init_idle();

    updi_send_break(delay_ms);
    if (!updi_read_sib(sib)) {
        updi_line_deinit();
        return PROG_ERR_NO_TARGET;
    }

    /* Validate printable ASCII family string in SIB[0..6] */
    bool is_mega = (strncmp((const char *)sib, "megaAVR", 7) == 0);
    bool is_tiny = (strncmp((const char *)sib, "tinyAVR", 7) == 0);
    bool is_dx   = (strncmp((const char *)sib, "AVR", 3) == 0);

    if (!is_mega && !is_tiny && !is_dx) {
        updi_line_deinit();
        return PROG_ERR_NO_TARGET;
    }

    target_family_t fam = is_dx ? TARGET_AVR_DX : TARGET_AVR_TINY_MEGA;
    if (detected_out != NULL) *detected_out = fam;

    uart_log_puts("\r\n----------------------------------------------\r\n");
    uart_log_puts(" CONNECTED BOARD : ");
    uart_log_puts(is_dx ? "AVR-Dx Curiosity Nano\r\n" : "tinyAVR / megaAVR-0 Board\r\n");
    uart_log_puts(" PROTOCOL        : AVR UPDI (1-wire)\r\n");
    uart_log_puts(" SIB             : ");
    for (uint8_t i = 0; i < 16U; i++) {
        char c = (sib[i] >= 32 && sib[i] <= 126) ? (char)sib[i] : '.';
        uart_log_putc(c);
    }
    uart_log_puts("\r\n----------------------------------------------\r\n");

    const fw_slot_t *slot = fw_registry_get(fam);
    if (slot == NULL || slot->data == NULL || slot->len == 0UL) {
        uart_log_puts("[UPDI] No firmware image loaded for this AVR slot.\r\n");
        updi_exit();
        return PROG_ERR_NO_IMAGE;
    }

    if (!updi_chip_erase(delay_ms) || !updi_enter_nvmprog(delay_ms)) {
        uart_log_puts("[ERR] UPDI erase/NVMProg entry failed\r\n");
        updi_exit();
        return PROG_ERR_ERASE;
    }

    if (is_dx) {
        /* AVR-DA/DB/DD/EA: 24-bit flash base 0x800000, FLWR mode */
        const uint32_t flash_base = 0x800000UL;
        if (!updi_nvm_wait_ready(delay_ms) ||
            !updi_sts8(AVR_NVMCTRL_CTRLA, AVR_V2_CMD_FLWR) ||
            !updi_set_ptr24(flash_base + slot->base_addr)) {
            updi_exit();
            return PROG_ERR_WRITE;
        }
        uint32_t pos = 0UL;
        while (pos < slot->len) {
            uint32_t chunk = (slot->len - pos > 64UL) ? 64UL : (slot->len - pos);
            if (!updi_write_block(&slot->data[pos], chunk)) {
                updi_exit();
                return PROG_ERR_WRITE;
            }
            pos += chunk;
            if (on_progress != NULL) on_progress();
        }
        if (!updi_nvm_wait_ready(delay_ms)) {
            updi_exit();
            return PROG_ERR_WRITE;
        }
        updi_sts8(AVR_NVMCTRL_CTRLA, AVR_V2_CMD_NONE);

        /* Verify */
        if (!updi_set_ptr24(flash_base + slot->base_addr)) {
            updi_exit();
            return PROG_ERR_VERIFY;
        }
    } else {
        /* tinyAVR / megaAVR-0: mapped flash base 0x8000 (tiny) or 0x4000 (mega0) */
        uint16_t mapped_base = is_mega ? 0x4000U : 0x8000U;
        uint32_t page_size   = is_mega ? 128UL   : 64UL;
        for (uint32_t off = 0UL; off < slot->len; off += page_size) {
            uint32_t chunk = (slot->len - off > page_size) ? page_size : (slot->len - off);
            if (!updi_nvm_wait_ready(delay_ms) ||
                !updi_set_ptr16((uint16_t)(mapped_base + slot->base_addr + off)) ||
                !updi_write_block(&slot->data[off], chunk) ||
                !updi_sts8(AVR_NVMCTRL_CTRLA, AVR_V0_CMD_ERWP) ||
                !updi_nvm_wait_ready(delay_ms)) {
                updi_exit();
                return PROG_ERR_WRITE;
            }
            if (on_progress != NULL) on_progress();
        }
        if (!updi_set_ptr16((uint16_t)(mapped_base + slot->base_addr))) {
            updi_exit();
            return PROG_ERR_VERIFY;
        }
    }

    /* Readback verify */
    uint8_t vbuf[32];
    uint32_t pos = 0UL;
    while (pos < slot->len) {
        uint32_t chunk = (slot->len - pos > sizeof(vbuf)) ? sizeof(vbuf) : (slot->len - pos);
        if (!updi_read_block(vbuf, chunk) || memcmp(vbuf, &slot->data[pos], chunk) != 0) {
            uart_log_puts("[ERR] UPDI verify mismatch\r\n");
            updi_exit();
            return PROG_ERR_VERIFY;
        }
        pos += chunk;
        if (on_progress != NULL) on_progress();
    }

    updi_exit();
    uart_log_puts("[DONE] AVR UPDI target programmed & running!\r\n");
    return PROG_OK;
}
