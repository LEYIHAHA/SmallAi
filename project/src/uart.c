/*
 * USART1 driver: PA9 = TX, PA10 = RX, 460800 8N1.
 * RX is interrupt driven into a ring buffer, TX is polled.
 */
#include "stm32f103.h"
#include "uart.h"

#define RX_RING 256u
static uint8_t rx_ring[RX_RING];
static volatile uint16_t rx_head, rx_tail;

void uart_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_USART1EN | RCC_APB2ENR_AFIOEN;

    /* PA9: alternate function push-pull 50MHz (0xB); PA10: floating input (0x4) */
    GPIOA->CRH = (GPIOA->CRH & ~0x00000FF0u) | ((0xBu << 4) | (0x4u << 8));

    USART1->CR1 = 0;
    USART1->BRR = 156; /* 72MHz / (16 * 460800) = 9.765625 -> 0x9C = 461538 baud (+0.16%) */
    USART1->CR2 = 0;
    USART1->CR3 = 0;
    USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;

    nvic_enable_irq(IRQ_USART1);
}

void uart_putc(uint8_t c)
{
    while ((USART1->SR & USART_SR_TXE) == 0) {
    }
    USART1->DR = c;
}

void uart_write(const uint8_t *buf, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++) {
        uart_putc(buf[i]);
    }
    while ((USART1->SR & USART_SR_TC) == 0) {
    }
}

int uart_rx_pop(uint8_t *b)
{
    if (rx_tail == rx_head) {
        return 0;
    }
    *b = rx_ring[rx_tail];
    rx_tail = (uint16_t)((rx_tail + 1) & (RX_RING - 1));
    return 1;
}

void USART1_IRQHandler(void)
{
    if (USART1->SR & (USART_SR_RXNE | 0x000Fu)) { /* RXNE, PE, FE, NE, ORE */
        uint8_t c = (uint8_t)USART1->DR;     /* reading DR clears RXNE */
        uint16_t nh = (uint16_t)((rx_head + 1) & (RX_RING - 1));
        if (nh != rx_tail) {
            rx_ring[rx_head] = c;
            rx_head = nh;
        }
    }
}
