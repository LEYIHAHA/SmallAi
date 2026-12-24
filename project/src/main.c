/*
 * SmallAI: on-device handwritten character recognition (0-9, a-z) on STM32F103C8T6.
 *
 *   PC (mouse canvas) --USB CDC or USART1--> MCU --int8 CNN--> top-3 result --> PC
 *
 * Clock: 72 MHz from 8 MHz HSE x9 PLL, USB clock = 48 MHz (PLL / 1.5).
 */
#include "stm32f103.h"
#include "uart.h"
#include "usb_cdc.h"
#include "proto.h"
#include "model.h"

static void clock_init(void)
{
    /* Flash: 2 wait states (48MHz < SYSCLK <= 72MHz), prefetch on */
    FLASH->ACR = (FLASH->ACR & ~0x7u) | (0x2u | 0x10u);

    /* HSE on */
    RCC->CR |= RCC_CR_HSEON;
    uint32_t timeout = 200000u;
    while (((RCC->CR & RCC_CR_HSERDY) == 0u) && --timeout) {
    }

    /* CFGR: PLLSRC=HSE, PLLMUL=x9, PPRE1=/2 (APB1 36MHz), PPRE2=/1, USBPRE=PLL/1.5 */
    RCC->CFGR = (0x1u << 16) | (0x7u << 18) | (0x4u << 8);

    /* PLL on and wait */
    RCC->CR |= RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) == 0u) {
    }

    /* switch SYSCLK to PLL */
    RCC->CFGR |= 0x2u;
    while ((RCC->CFGR & 0xCu) != 0x8u) {
    }
}

static void led_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPCEN;
    /* PC13: output push-pull 2 MHz */
    GPIOC->CRH = (GPIOC->CRH & ~(0xFu << 20)) | (0x2u << 20);
    GPIOC->BSRR = (1u << 13); /* LED off (active low) */
}

int main(void)
{
    clock_init();
    led_init();
    dwt_init();
    proto_init();
    uart_init();
    usb_cdc_init();

    for (;;) {
        uint8_t b;
        while (uart_rx_pop(&b)) {
            proto_rx_byte(b, SRC_UART);
        }
        while (usb_cdc_read(&b)) {
            proto_rx_byte(b, SRC_USB);
        }
        proto_poll();

        /* PC13 LED: on when USB is enumerated or while a frame is being processed (150 ms) */
        if (usb_cdc_configured() || (uint32_t)(DWT_CYCCNT - g_last_activity_cyc) < (72000000u / 8u)) {
            GPIOC->BRR = (1u << 13);
        } else {
            GPIOC->BSRR = (1u << 13);
        }
    }
}
