#ifndef UART_LOG_H
#define UART_LOG_H

#include <stdint.h>

void uart_log_init(void);
void uart_log_putc(char c);
void uart_log_puts(const char *s);
void uart_log_hex32(uint32_t val);
void uart_log_u32(uint32_t val);

#endif /* UART_LOG_H */
