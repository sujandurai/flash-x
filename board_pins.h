/*
 * Host Pin Configuration — PIC32CM5164LS00048 Standalone PIC32 Programmer
 *
 * All target SWD/RESET pins remain strictly High-Z (inputs, no pulls) while
 * waiting for a target board so nothing is driven onto an unconnected target.
 */

#ifndef BOARD_PINS_H
#define BOARD_PINS_H

#include <xc.h>
#include <stdint.h>
#include <stdbool.h>

/* Host clock speed (OSC16M configured to 16 MHz at startup) */
#define HOST_CPU_HZ         (16000000UL)

/* Host onboard user button SW0: PA23 (active-low, internal pull-up) */
#define SW0_PIN             (23U)
#define SW0_MSK             (1UL << SW0_PIN)

/* Target SWD & Reset pins (on Port A) */
#define TGT_RST_PIN         (3U)    /* PA03 -> Slave RESET_N / nRST (open-drain) */
#define TGT_RST_MSK         (1UL << TGT_RST_PIN)

#define SWCLK_PIN           (4U)    /* PA04 -> Slave SWCLK (PA30 on LS00, PC08 on GC00) */
#define SWCLK_MSK           (1UL << SWCLK_PIN)

#define SWDIO_PIN           (5U)    /* PA05 <-> Slave SWDIO (PA31 on LS00, PC07 on GC00) */
#define SWDIO_MSK           (1UL << SWDIO_PIN)

/* Automatic target detection pins (either one triggers auto-flash) */
#define TGT_DET_PIN         (6U)    /* PA06: active-low (pull-up). Connect to Slave GND */
#define TGT_DET_MSK         (1UL << TGT_DET_PIN)

#define TGT_VTG_PIN         (7U)    /* PA07: active-high (pull-down). Connect to Slave 3V3 */
#define TGT_VTG_MSK         (1UL << TGT_VTG_PIN)

/* Diagnostic UART log via onboard nEDBG Virtual COM (SERCOM3, 115200 8N1) */
#define LOG_TX_PIN          (8U)    /* PB08 -> SERCOM3_PAD0 (TX) */
#define LOG_RX_PIN          (9U)    /* PB09 -> SERCOM3_PAD1 (RX) */
#define LOG_BAUDRATE        (115200UL)

/* PORT_SEC shorthand for Port A (group 0) and Port B (group 1) */
#define PORTA_SEC           (PORT_SEC_REGS->GROUP[0])
#define PORTB_SEC           (PORT_SEC_REGS->GROUP[1])

static inline bool sw0_pressed(void)
{
    return (PORTA_SEC.PORT_IN & SW0_MSK) == 0UL;
}

static inline bool target_pin_detected(void)
{
    bool det_low  = ((PORTA_SEC.PORT_IN & TGT_DET_MSK) == 0UL);
    bool vtg_high = ((PORTA_SEC.PORT_IN & TGT_VTG_MSK) != 0UL);
    return det_low || vtg_high;
}

#endif /* BOARD_PINS_H */
