/*
 * FLASH_X — Static Standalone PIC32 Programmer with Runtime Wi-Fi/UART FW_STORE
 *
 * Host code (0x00000000 - 0x00008FFF, 36 KB) stays PERMANENT — you NEVER need
 * to edit main.c / newmain.c or recompile the host to change target firmware!
 *
 * Target firmware lives in the dedicated FW_STORE partition:
 *   0x00009000 - 0x0000901F : 32-byte fw_store_hdr_t ("FXFW", size, CRC-32, "READ")
 *   0x00009020 - 0x0003FFFF : Raw target binary (up to 225,248 bytes / ~220 KB)
 *
 * Auto-flashes the connected PIC32 slave whenever:
 *   1. A complete new firmware image arrives in FW_STORE via Wi-Fi / UART (SERCOM3)
 *   2. A target board is plugged in (PA06 LOW or PA07 HIGH)
 *   3. SW0 (PA23) is pressed manually
 */

#include <xc.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "board_pins.h"
#include "flash_layout.h"
#include "fw_store.h"
#include "uart_ota.h"
#include "target_id.h"
#include "swd.h"
#include "pic32cm_prog.h"
#include "uart_log.h"

typedef enum {
    STATE_WAIT = 0,
    STATE_PROGRAM,
    STATE_DONE,
    STATE_ERROR
} app_state_t;

static void clock_init_16mhz(void)
{
    NVMCTRL_SEC_REGS->NVMCTRL_CTRLB =
        (NVMCTRL_SEC_REGS->NVMCTRL_CTRLB & ~NVMCTRL_CTRLB_RWS_Msk) |
        NVMCTRL_CTRLB_RWS(1U);

    OSCCTRL_REGS->OSCCTRL_OSC16MCTRL =
        (OSCCTRL_REGS->OSCCTRL_OSC16MCTRL & ~OSCCTRL_OSC16MCTRL_FSEL_Msk) |
        OSCCTRL_OSC16MCTRL_FSEL_16MHZ |
        OSCCTRL_OSC16MCTRL_ENABLE_Msk;

    while ((OSCCTRL_REGS->OSCCTRL_STATUS & OSCCTRL_STATUS_OSC16MRDY_Msk) == 0UL) {
    }
}

static void delay_ms(uint32_t ms)
{
    SysTick->LOAD = (HOST_CPU_HZ / 1000UL) - 1UL;
    SysTick->VAL  = 0UL;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;

    while (ms > 0UL) {
        while ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) == 0UL) {
        }
        ms--;
    }
    SysTick->CTRL = 0UL;
}

static void host_pins_init(void)
{
    MCLK_REGS->MCLK_APBAMASK |= MCLK_APBAMASK_PORT_Msk;

    /* Manual button SW0: PA23 (active-low, internal pull-up) */
    PORTA_SEC.PORT_DIRCLR = SW0_MSK;
    PORTA_SEC.PORT_OUTSET = SW0_MSK;
    PORTA_SEC.PORT_PINCFG[SW0_PIN] = PORT_PINCFG_INEN_Msk | PORT_PINCFG_PULLEN_Msk;

    /* Auto-detect pin PA06 (active-low, internal pull-up -> tie to target GND) */
    PORTA_SEC.PORT_DIRCLR = TGT_DET_MSK;
    PORTA_SEC.PORT_OUTSET = TGT_DET_MSK;
    PORTA_SEC.PORT_PINCFG[TGT_DET_PIN] = PORT_PINCFG_INEN_Msk | PORT_PINCFG_PULLEN_Msk;

    /* Auto-detect pin PA07 (active-high, internal pull-down -> tie to target 3V3) */
    PORTA_SEC.PORT_DIRCLR = TGT_VTG_MSK;
    PORTA_SEC.PORT_OUTCLR = TGT_VTG_MSK;
    PORTA_SEC.PORT_PINCFG[TGT_VTG_PIN] = PORT_PINCFG_INEN_Msk | PORT_PINCFG_PULLEN_Msk;

    /* Keep all target SWD/RESET pins High-Z on boot */
    swd_deinit();
}

static void wait_for_sw0_release(void)
{
    while (sw0_pressed()) {
        delay_ms(20U);
    }
    delay_ms(30U);
}

static void print_store_status(void)
{
    fw_store_hdr_t hdr;
    if (fw_store_get_valid(&hdr, NULL)) {
        uart_log_puts(" FW_IMG   : VALID @ ");
        uart_log_hex32(FW_STORE_DATA_ADDR);
        uart_log_puts(" (");
        uart_log_u32(hdr.image_size);
        uart_log_puts(" B, CRC=");
        uart_log_hex32(hdr.crc32);
        uart_log_puts(")\r\n");
    } else {
        uart_log_puts(" FW_IMG   : EMPTY (send FXFW frame over UART/Wi-Fi)\r\n");
    }
}

int main(void)
{
    clock_init_16mhz();
    host_pins_init();
    uart_log_init();

    uart_log_puts("\r\n==============================================\r\n");
    uart_log_puts(" FLASH_X Standalone PIC32 Programmer (OTA)\r\n");
    uart_log_puts(" PROG     : ");
    uart_log_hex32(PROG_FLASH_START);
    uart_log_puts(" - ");
    uart_log_hex32(PROG_FLASH_END);
    uart_log_puts(" (36 KB)\r\n");
    uart_log_puts(" FW_STORE : ");
    uart_log_hex32(FW_STORE_START);
    uart_log_puts(" - ");
    uart_log_hex32(FW_STORE_END);
    uart_log_puts(" (220 KB)\r\n");
    print_store_status();
    uart_log_puts("==============================================\r\n");
    uart_log_puts("[WAIT] Listening on UART/Wi-Fi & waiting for slave...\r\n");

    app_state_t state = STATE_WAIT;
    bool prev_detected = target_pin_detected();

    while (1) {
        /* Always poll Wi-Fi/UART receiver first (never blocks main loop) */
        if (uart_ota_poll()) {
            print_store_status();
            state = STATE_PROGRAM;
        }

        switch (state) {
            case STATE_WAIT:
            {
                bool now_detected = target_pin_detected();
                if (sw0_pressed()) {
                    uart_log_puts("[DETECT] Manual SW0 trigger\r\n");
                    wait_for_sw0_release();
                    state = STATE_PROGRAM;
                } else if (now_detected) {
                    delay_ms(300U);
                    if (target_pin_detected()) {
                        uart_log_puts("[DETECT] Target board connected!\r\n");
                        state = STATE_PROGRAM;
                    }
                }
                prev_detected = now_detected;
                break;
            }

            case STATE_PROGRAM:
            {
                fw_store_hdr_t hdr;
                if (!fw_store_get_valid(&hdr, NULL)) {
                    uart_log_puts("[ERR] FW_STORE empty or CRC invalid. Send FXFW image first.\r\n");
                    state = STATE_ERROR;
                    break;
                }

                target_family_t detected = TARGET_NONE;
                uart_log_puts("\r\n[SCAN] Flashing slave from FW_STORE (");
                uart_log_u32(hdr.image_size);
                uart_log_puts(" B @ ");
                uart_log_hex32(FW_STORE_DATA_ADDR);
                uart_log_puts(")...\r\n");

                prog_status_t st = arm_swd_probe_and_flash(delay_ms, NULL, &detected);
                swd_deinit();

                if (st == PROG_OK) {
                    state = STATE_DONE;
                } else {
                    uart_log_puts("[ERR] Status code=");
                    uart_log_u32((uint32_t)st);
                    uart_log_puts("\r\n");
                    state = STATE_ERROR;
                }
                prev_detected = target_pin_detected();
                break;
            }

            case STATE_DONE:
            case STATE_ERROR:
            {
                bool now_detected = target_pin_detected();
                if (sw0_pressed()) {
                    uart_log_puts("[DETECT] Retry / re-flash via SW0\r\n");
                    wait_for_sw0_release();
                    state = STATE_PROGRAM;
                } else if (prev_detected && !now_detected) {
                    uart_log_puts("[WAIT] Target disconnected. Ready.\r\n");
                    state = STATE_WAIT;
                }
                prev_detected = now_detected;
                break;
            }
        }
    }
}
