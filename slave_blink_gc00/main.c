/*
 * Standalone Slave LED Blink Firmware for PIC32CM5112GC00048 (EV23Z30A)
 *
 * - Runs completely standalone from Flash 0x0C000000 (NO bootloader dependency)
 * - Uses polled SysTick with reset default CPU clock (48 MHz -> wait: check default)
 *   Wait: OSCCTRL/OSCHF reset default on PIC32CM-GC00 is 4 MHz OSCHF, so 1 ms = 4000 cycles!
 *   (Uses a safe 100 ms blink rate on PD07 — active-HIGH on EV23Z30A Curiosity Nano)
 */

#include <xc.h>
#include <stdint.h>

#define LED_PIN_MSK   (1UL << 7)    /* PD07 on PIC32CM GC00 Curiosity Nano (active-HIGH) */
#define CPU_HZ        (4000000UL)   /* Reset default OSCHF = 4 MHz */

static void delay_ms(uint32_t ms)
{
    SysTick->LOAD = (CPU_HZ / 1000UL) - 1UL;
    SysTick->VAL  = 0UL;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;

    while (ms > 0UL) {
        while ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) == 0UL) {
        }
        ms--;
    }

    SysTick->CTRL = 0UL;
}

int main(void)
{
    /* PD07 = PORT GROUP[3], pin 7 (active-HIGH yellow LED0 on EV23Z30A) */
    PORT_REGS->GROUP[3].PORT_PINCFG[7] = 0x00U;
    PORT_REGS->GROUP[3].PORT_DIRSET    = LED_PIN_MSK;
    PORT_REGS->GROUP[3].PORT_OUTSET    = LED_PIN_MSK; /* Start LED ON */

    while (1) {
        PORT_REGS->GROUP[3].PORT_OUTTGL = LED_PIN_MSK;
        delay_ms(500UL);
    }
}
