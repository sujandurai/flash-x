/*
 * Standalone LED Blink Firmware for AVR-IoT Cellular Mini (AVR128DB48)
 *
 * - Default 4 MHz OSCHF clock at reset (no fuses or crystal needed)
 * - Active-LOW Yellow User LED2 on PA2 (500 ms toggle = 1 Hz blink)
 * - Zero bootloader dependency
 */

#define F_CPU 4000000UL
#include <avr/io.h>
#include <util/delay.h>

#define LED_MSK (PIN2_bm)   /* PA2 = LED2 (Yellow, active-LOW) */

int main(void)
{
    PORTA.DIRSET = LED_MSK;
    PORTA.OUTCLR = LED_MSK; /* Start LED ON (active-low) */

    while (1) {
        _delay_ms(500);
        PORTA.OUTTGL = LED_MSK;
    }
}
