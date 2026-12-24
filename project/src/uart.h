#ifndef UART_H
#define UART_H

#include <stdint.h>

void uart_init(void);
void uart_putc(uint8_t c);
void uart_write(const uint8_t *buf, uint16_t len);
int  uart_rx_pop(uint8_t *b);

/* Implemented in proto.c: called from USART1 RX interrupt */
void proto_rx_byte(uint8_t b, uint8_t src);

#define SRC_UART 0
#define SRC_USB  1

#endif
