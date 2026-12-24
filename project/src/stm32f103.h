/*
 * Minimal register definitions for STM32F103C8T6 (medium density).
 * Only the peripherals used by this project are declared.
 */
#ifndef STM32F103_H
#define STM32F103_H

#include <stdint.h>

#define __IO volatile
#define __I  volatile const

/* ---------------- Core peripherals ---------------- */

typedef struct {
    __IO uint32_t CTRL;
    __IO uint32_t LOAD;
    __IO uint32_t VAL;
    __I  uint32_t CALIB;
} SysTick_Type;

#define SysTick   ((SysTick_Type *)0xE000E010UL)
#define DWT_CTRL   (*(__IO uint32_t *)0xE0001000UL)
#define DWT_CYCCNT (*(__IO uint32_t *)0xE0001004UL)
#define DEMCR      (*(__IO uint32_t *)0xE000EDFCUL)

static inline void dwt_init(void)
{
    DEMCR |= (1UL << 24);        /* TRCENA: enable DWT */
    DWT_CYCCNT = 0;
    DWT_CTRL |= 1UL;             /* CYCCNTENA: enable cycle counter */
}

static inline void nvic_enable_irq(uint8_t irq)
{
    *(__IO uint32_t *)(0xE000E100UL + 4u * (irq >> 5)) = (1UL << (irq & 31u));
}

static inline void irq_disable(void) { __asm volatile("cpsid i" ::: "memory"); }
static inline void irq_enable(void)  { __asm volatile("cpsie i" ::: "memory"); }

/* ---------------- Peripheral registers ---------------- */

typedef struct {
    __IO uint32_t CR;
    __IO uint32_t CFGR;
    __IO uint32_t CIR;
    __IO uint32_t APB2RSTR;
    __IO uint32_t APB1RSTR;
    __IO uint32_t AHBENR;
    __IO uint32_t APB2ENR;
    __IO uint32_t APB1ENR;
    __IO uint32_t BDCR;
    __IO uint32_t CSR;
} RCC_TypeDef;

typedef struct {
    __IO uint32_t ACR;
    __IO uint32_t KEYR;
    __IO uint32_t OPTKEYR;
    __IO uint32_t SR;
    __IO uint32_t CR;
    __IO uint32_t AR;
    __IO uint32_t RESERVED;
    __IO uint32_t OBR;
    __IO uint32_t WRPR;
} FLASH_TypeDef;

typedef struct {
    __IO uint32_t CRL;
    __IO uint32_t CRH;
    __IO uint32_t IDR;
    __IO uint32_t ODR;
    __IO uint32_t BSRR;
    __IO uint32_t BRR;
    __IO uint32_t LCKR;
} GPIO_TypeDef;

typedef struct {
    __IO uint32_t SR;
    __IO uint32_t DR;
    __IO uint32_t BRR;
    __IO uint32_t CR1;
    __IO uint32_t CR2;
    __IO uint32_t CR3;
    __IO uint32_t GTPR;
} USART_TypeDef;

typedef struct {
    __IO uint32_t EPR[8];   /* EP0R .. EP7R, offset 0x00 - 0x1C */
    __IO uint32_t RESERVED[8];
    __IO uint32_t CNTR;     /* 0x40 */
    __IO uint32_t ISTR;     /* 0x44 */
    __IO uint32_t FNR;      /* 0x48 */
    __IO uint32_t DADDR;    /* 0x4C */
    __IO uint32_t BTABLE;   /* 0x50 */
    __IO uint32_t LPMCSR;   /* 0x54 */
    __IO uint32_t BCDR;     /* 0x58 */
} USB_TypeDef;

/* ---------------- Base addresses ---------------- */

#define USART1_BASE 0x40013800UL
#define GPIOA_BASE  0x40010800UL
#define GPIOB_BASE  0x40010C00UL
#define GPIOC_BASE  0x40011000UL
#define RCC_BASE    0x40021000UL
#define FLASH_BASE_P 0x40022000UL
#define USB_BASE    0x40005C00UL
#define USB_PMA_BASE 0x40006000UL

#define USART1 ((USART_TypeDef *)USART1_BASE)
#define GPIOA  ((GPIO_TypeDef *)GPIOA_BASE)
#define GPIOB  ((GPIO_TypeDef *)GPIOB_BASE)
#define GPIOC  ((GPIO_TypeDef *)GPIOC_BASE)
#define RCC    ((RCC_TypeDef *)RCC_BASE)
#define FLASH  ((FLASH_TypeDef *)FLASH_BASE_P)
#define USB    ((USB_TypeDef *)USB_BASE)

/* ---------------- RCC bits ---------------- */

#define RCC_CR_HSION    (1UL << 0)
#define RCC_CR_HSIRDY   (1UL << 1)
#define RCC_CR_HSEON    (1UL << 16)
#define RCC_CR_HSERDY   (1UL << 17)
#define RCC_CR_PLLON    (1UL << 24)
#define RCC_CR_PLLRDY   (1UL << 25)

#define RCC_APB2ENR_AFIOEN  (1UL << 0)
#define RCC_APB2ENR_IOPAEN  (1UL << 2)
#define RCC_APB2ENR_IOPBEN  (1UL << 3)
#define RCC_APB2ENR_IOPCEN  (1UL << 4)
#define RCC_APB2ENR_USART1EN (1UL << 14)

#define RCC_APB1ENR_USART2EN (1UL << 17)
#define RCC_APB1ENR_USBEN    (1UL << 23)

/* ---------------- USART bits ---------------- */

#define USART_SR_RXNE (1UL << 5)
#define USART_SR_TC   (1UL << 6)
#define USART_SR_TXE  (1UL << 7)

#define USART_CR1_RE     (1UL << 2)
#define USART_CR1_TE     (1UL << 3)
#define USART_CR1_RXNEIE (1UL << 5)
#define USART_CR1_UE     (1UL << 13)

/* ---------------- USB bits ---------------- */

#define USB_CNTR_FRES   (1UL << 0)
#define USB_CNTR_PWDN   (1UL << 1)
#define USB_CNTR_RESETM (1UL << 10)
#define USB_CNTR_SUSPM  (1UL << 11)
#define USB_CNTR_WKUPM  (1UL << 12)
#define USB_CNTR_ERRM   (1UL << 13)
#define USB_CNTR_PMAOVRM (1UL << 14)
#define USB_CNTR_CTRM   (1UL << 15)

#define USB_ISTR_EP_ID  0x000FUL
#define USB_ISTR_DIR    (1UL << 4)
#define USB_ISTR_ESOF   (1UL << 8)
#define USB_ISTR_SOF    (1UL << 9)
#define USB_ISTR_RESET  (1UL << 10)
#define USB_ISTR_SUSP   (1UL << 11)
#define USB_ISTR_WKUP   (1UL << 12)
#define USB_ISTR_ERR    (1UL << 13)
#define USB_ISTR_PMAOVR (1UL << 14)
#define USB_ISTR_CTR    (1UL << 15)

#define USB_DADDR_EF    (1UL << 7)

/* Endpoint register bits */
#define EP_RX_CTR   0x8000u
#define EP_RX_DTOG  0x4000u
#define EP_RX_STAT  0x3000u
#define EP_SETUP    0x0800u
#define EP_TYPE     0x0600u
#define EP_KIND     0x0100u
#define EP_TX_CTR   0x0080u
#define EP_TX_DTOG  0x0040u
#define EP_TX_STAT  0x0030u
#define EP_ADDR     0x000Fu

#define EP_TYPE_BULK      0x0000u
#define EP_TYPE_CONTROL   0x0200u
#define EP_TYPE_ISO       0x0400u
#define EP_TYPE_INTERRUPT 0x0600u

#define EP_STAT_DISABLED 0x0000u
#define EP_TX_STAT_DISABLED 0x0000u
#define EP_RX_STAT_DISABLED 0x0000u
#define EP_TX_STAT_NAK   0x0020u
#define EP_TX_STAT_STALL 0x0010u
#define EP_TX_STAT_VALID 0x0030u
#define EP_RX_STAT_STALL 0x1000u
#define EP_RX_STAT_NAK   0x2000u
#define EP_RX_STAT_VALID 0x3000u

/* IRQ numbers */
#define IRQ_USB_LP 20
#define IRQ_USART1 37

#endif /* STM32F103_H */
