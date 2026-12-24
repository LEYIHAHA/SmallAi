/*
 * Startup file for STM32F103C8T6: vector table, .data/.bss init, jump to main.
 */
#include <stdint.h>

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;
extern int main(void);

void Reset_Handler(void);
void Default_Handler(void);

void NMI_Handler(void)        __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void MemManage_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void BusFault_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void UsageFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void)        __attribute__((weak, alias("Default_Handler")));
void DebugMon_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void)     __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void)    __attribute__((weak, alias("Default_Handler")));
void USB_LP_CAN1_RX0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART1_IRQHandler(void)  __attribute__((weak, alias("Default_Handler")));

typedef void (*vector_t)(void);

__attribute__((section(".isr_vector"), used))
const vector_t g_vectors[] = {
    (vector_t)&_estack,
    Reset_Handler,
    NMI_Handler,
    HardFault_Handler,
    MemManage_Handler,
    BusFault_Handler,
    UsageFault_Handler,
    0, 0, 0, 0,
    SVC_Handler,
    DebugMon_Handler,
    0,
    PendSV_Handler,
    SysTick_Handler,
    /* external interrupts, IRQ0 .. */
    [16 + 0]  = Default_Handler, /* WWDG */
    [16 + 1]  = Default_Handler, /* PVD */
    [16 + 2]  = Default_Handler, /* TAMPER */
    [16 + 3]  = Default_Handler, /* RTC */
    [16 + 4]  = Default_Handler, /* FLASH */
    [16 + 5]  = Default_Handler, /* RCC */
    [16 + 6]  = Default_Handler, /* EXTI0 */
    [16 + 7]  = Default_Handler, /* EXTI1 */
    [16 + 8]  = Default_Handler, /* EXTI2 */
    [16 + 9]  = Default_Handler, /* EXTI3 */
    [16 + 10] = Default_Handler, /* EXTI4 */
    [16 + 20] = USB_LP_CAN1_RX0_IRQHandler,
    [16 + 37] = USART1_IRQHandler,
};

void Default_Handler(void)
{
    for (;;) {
    }
}

void Reset_Handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }
    for (dst = &_sbss; dst < &_ebss;) {
        *dst++ = 0;
    }
    main();
    for (;;) {
    }
}
