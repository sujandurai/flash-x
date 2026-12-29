/*
 * Standalone Slave LED Blink Firmware for PIC32CM5164LS00048 Curiosity Nano
 *
 * - Runs completely standalone from Flash 0x00000000 (NO bootloader dependency)
 * - Uses default 4 MHz OSC16M clock (zero crystal/PLL dependency)
 * - Uses polled SysTick for exact 500 ms LED toggle (1 Hz blink)
 * - Built-in yellow user LED: PA15 (active-low: LOW = ON, HIGH = OFF)
 */

#include <xc.h>
#include <stdint.h>

#define LED_PIN_MSK   (1UL << 15)    /* PA15 on PIC32CM LS00 Curiosity Nano */
#define CPU_HZ        (4000000UL)    /* Reset default OSC16M = 4 MHz */

static void delay_ms(uint32_t ms)
{
    /* Polled SysTick: 1 ms per reload at 4 MHz (4000 cycles - 1) */
    SysTick->LOAD = (CPU_HZ / 1000UL) - 1UL;
    SysTick->VAL  = 0UL;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;

    while (ms > 0UL) {
        while ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) == 0UL) {
            /* wait for 1 ms tick */
        }
        ms--;
    }

    SysTick->CTRL = 0UL;
}

int main(void)
{
    /* Configure PA15 as digital output (Secure PORT alias at reset) */
    PORT_SEC_REGS->GROUP[0].PORT_PINCFG[15] = 0x00U;
    PORT_SEC_REGS->GROUP[0].PORT_DIRSET     = LED_PIN_MSK;
    PORT_SEC_REGS->GROUP[0].PORT_OUTCLR     = LED_PIN_MSK; /* Start LED ON */

    while (1) {
        PORT_SEC_REGS->GROUP[0].PORT_OUTTGL = LED_PIN_MSK;
        delay_ms(500UL);
    }
}
