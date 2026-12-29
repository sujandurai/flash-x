/*
 * Polled diagnostic UART logger on SERCOM3 (PB08 = TX / PAD0, PB09 = RX / PAD1)
 * 115200 baud, 8N1, clocked from OSC16M @ 16 MHz.
 * Connects directly to the PIC32CM LS00 Curiosity Nano Virtual COM port.
 */

#include "uart_log.h"
#include "board_pins.h"

void uart_log_init(void)
{
    /* Enable SERCOM3 APB bus clock */
    MCLK_REGS->MCLK_APBCMASK |= MCLK_APBCMASK_SERCOM3_Msk;

    /* Route GCLK0 (16 MHz) to SERCOM3 core clock */
    GCLK_REGS->GCLK_PCHCTRL[SERCOM3_GCLK_ID_CORE] =
        GCLK_PCHCTRL_GEN_GCLK0 | GCLK_PCHCTRL_CHEN_Msk;
    while ((GCLK_REGS->GCLK_PCHCTRL[SERCOM3_GCLK_ID_CORE] & GCLK_PCHCTRL_CHEN_Msk) == 0UL) {
    }

    /* Configure PB08 (PAD0, TX) and PB09 (PAD1, RX) to PMUX function D (3) */
    PORTB_SEC.PORT_PINCFG[LOG_TX_PIN] = PORT_PINCFG_PMUXEN_Msk;
    PORTB_SEC.PORT_PINCFG[LOG_RX_PIN] = PORT_PINCFG_PMUXEN_Msk | PORT_PINCFG_INEN_Msk;
    PORTB_SEC.PORT_PMUX[LOG_TX_PIN >> 1] =
        PORT_PMUX_PMUXE(MUX_PB08D_SERCOM3_PAD0) |
        PORT_PMUX_PMUXO(MUX_PB09D_SERCOM3_PAD1);

    /* Software reset SERCOM3 */
    SERCOM3_REGS->USART_INT.SERCOM_CTRLA = SERCOM_USART_INT_CTRLA_SWRST_Msk;
    while ((SERCOM3_REGS->USART_INT.SERCOM_SYNCBUSY & SERCOM_USART_INT_SYNCBUSY_SWRST_Msk) != 0UL) {
    }

    /* Arithmetic baud value: 65536 * (1 - 16 * BAUD / F_REF) */
    uint64_t num = (uint64_t)16U * (uint64_t)LOG_BAUDRATE * (uint64_t)65536U;
    uint16_t baud = (uint16_t)(65536U - (uint32_t)(num / HOST_CPU_HZ));
    SERCOM3_REGS->USART_INT.SERCOM_BAUD = baud;

    /* 8N1, LSB first, internal clock, TX = PAD0, RX = PAD1 */
    SERCOM3_REGS->USART_INT.SERCOM_CTRLA =
        SERCOM_USART_INT_CTRLA_MODE_USART_INT_CLK |
        SERCOM_USART_INT_CTRLA_DORD_Msk |
        SERCOM_USART_INT_CTRLA_TXPO_PAD0 |
        SERCOM_USART_INT_CTRLA_RXPO(1U) |
        SERCOM_USART_INT_CTRLA_SAMPR(0U);

    SERCOM3_REGS->USART_INT.SERCOM_CTRLB =
        SERCOM_USART_INT_CTRLB_TXEN_Msk |
        SERCOM_USART_INT_CTRLB_RXEN_Msk |
        SERCOM_USART_INT_CTRLB_CHSIZE_8_BIT;
    while ((SERCOM3_REGS->USART_INT.SERCOM_SYNCBUSY & SERCOM_USART_INT_SYNCBUSY_CTRLB_Msk) != 0UL) {
    }

    SERCOM3_REGS->USART_INT.SERCOM_CTRLA |= SERCOM_USART_INT_CTRLA_ENABLE_Msk;
    while ((SERCOM3_REGS->USART_INT.SERCOM_SYNCBUSY & SERCOM_USART_INT_SYNCBUSY_ENABLE_Msk) != 0UL) {
    }
}

void uart_log_putc(char c)
{
    while ((SERCOM3_REGS->USART_INT.SERCOM_INTFLAG & SERCOM_USART_INT_INTFLAG_DRE_Msk) == 0U) {
    }
    SERCOM3_REGS->USART_INT.SERCOM_DATA = (uint16_t)(uint8_t)c;
}

void uart_log_puts(const char *s)
{
    while (*s != '\0') {
        uart_log_putc(*s++);
    }
}

void uart_log_hex32(uint32_t val)
{
    static const char hex[] = "0123456789ABCDEF";
    uart_log_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        uart_log_putc(hex[(val >> shift) & 0xFUL]);
    }
}

void uart_log_u32(uint32_t val)
{
    char buf[12];
    int i = 0;
    if (val == 0UL) {
        uart_log_putc('0');
        return;
    }
    while (val > 0UL && i < 11) {
        buf[i++] = (char)('0' + (val % 10UL));
        val /= 10UL;
    }
    while (i > 0) {
        uart_log_putc(buf[--i]);
    }
}
