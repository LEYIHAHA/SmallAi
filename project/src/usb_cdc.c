/*
 * Bare-metal USB CDC ACM (virtual COM port) for STM32F103 USB-FS device.
 *
 * Endpoints:
 *   EP0  control (64B)
 *   EP1  bulk IN 0x81 / bulk OUT 0x01 (64B)  <- serial data
 *   EP2  interrupt IN 0x82 (16B)             <- CDC notification (unused, NAK)
 *
 * Packet memory (PMA) layout (BTABLE = 0):
 *   0x000..0x07F : BTABLE entries (8 EPs x 8 half-words)
 *   0x080..0x0BF : EP0 TX buffer  (64B)
 *   0x0C0..0x0FF : EP0 RX buffer  (64B)
 *   0x100..0x13F : EP1 TX buffer  (64B)
 *   0x140..0x17F : EP1 RX buffer  (64B)
 *   0x180..0x18F : EP2 TX buffer  (16B)
 */
#include "stm32f103.h"
#include "usb_cdc.h"
#include <string.h>

#define EP0_TX 0x80u
#define EP0_RX 0xC0u
#define EP1_TX 0x100u
#define EP1_RX 0x140u
#define EP2_TX 0x180u

#define USB_PMA ((volatile uint16_t *)USB_PMA_BASE)
/* BTABLE entry: k = 0 TX_ADDR, 1 TX_COUNT, 2 RX_ADDR, 3 RX_COUNT (values in 2-byte units) */
#define BT(ep, k) (USB_PMA[(ep) * 8u + (k)])

/* ---------------- descriptors ---------------- */

static const uint8_t dev_desc[18] = {
    0x12, 0x01,             /* bLength, DEVICE */
    0x00, 0x02,             /* bcdUSB 2.00 */
    0x02, 0x00, 0x00,       /* class CDC, subclass 0, protocol 0 (IAD used) */
    0x40,                   /* bMaxPacketSize0 = 64 */
    0x83, 0x04,             /* idVendor 0x0483 */
    0x40, 0x57,             /* idProduct 0x5740 (virtual COM port) */
    0x00, 0x01,             /* bcdDevice 1.00 */
    1, 2, 3,                /* string indexes */
    0x01                    /* bNumConfigurations */
};

static const uint8_t cfg_desc[75] = {
    /* --- IAD --- */
    0x08, 0x0B, 0x00, 0x02, 0x02, 0x02, 0x01, 0x00,
    /* --- CONFIG --- */
    0x09, 0x02, 0x4B, 0x00, 0x02, 0x01, 0x00, 0x80, 0x32,
    /* --- INTERFACE 0: CDC communication --- */
    0x09, 0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x01, 0x00,
    /* header functional */
    0x05, 0x24, 0x00, 0x10, 0x01,
    /* call management */
    0x05, 0x24, 0x01, 0x00, 0x01,
    /* ACM */
    0x04, 0x24, 0x02, 0x02,
    /* union */
    0x05, 0x24, 0x06, 0x00, 0x01,
    /* EP 0x82 interrupt IN */
    0x07, 0x05, 0x82, 0x03, 0x10, 0x00, 0x10,
    /* --- INTERFACE 1: CDC data --- */
    0x09, 0x04, 0x01, 0x00, 0x02, 0x0A, 0x00, 0x00, 0x00,
    /* EP 0x01 bulk OUT */
    0x07, 0x05, 0x01, 0x02, 0x40, 0x00, 0x00,
    /* EP 0x81 bulk IN */
    0x07, 0x05, 0x81, 0x02, 0x40, 0x00, 0x00,
};

static const char *const str_tbl[3] = {"SmallAI", "SmallAI HWR", "0001"};

/* ---------------- state ---------------- */

static uint8_t current_config;
static uint8_t ep0_buf[64];
static const uint8_t *ep0_src;
static uint16_t ep0_len, ep0_off;
static uint8_t ep0_stage; /* 0 idle, 2 expecting OUT data, 3 status-in sent */
static uint8_t ep0_addr_pending, ep0_addr_new;

#define TX_RING 512u
static uint8_t tx_ring[TX_RING];
static volatile uint16_t tx_head, tx_tail;
static volatile uint8_t tx_busy;

#define RX_RING 512u
static uint8_t rx_ring[RX_RING];
static volatile uint16_t rx_head, rx_tail;

/* ---------------- PMA helpers ---------------- */

static void pma_write(uint32_t addr, const uint8_t *src, uint16_t len)
{
    uint16_t i = 0;
    for (; (uint16_t)(i + 1u) < len; i = (uint16_t)(i + 2u)) {
        USB_PMA[(addr + i) >> 1] = (uint16_t)(src[i] | ((uint16_t)src[i + 1u] << 8));
    }
    if (i < len) {
        USB_PMA[(addr + i) >> 1] = src[i];
    }
}

static void pma_read(uint32_t addr, uint8_t *dst, uint16_t len)
{
    uint16_t i = 0;
    for (; (uint16_t)(i + 1u) < len; i = (uint16_t)(i + 2u)) {
        uint16_t v = USB_PMA[(addr + i) >> 1];
        dst[i] = (uint8_t)v;
        dst[i + 1u] = (uint8_t)(v >> 8);
    }
    if (i < len) {
        dst[i] = (uint8_t)USB_PMA[(addr + i) >> 1];
    }
}

/* ---------------- endpoint register helpers ----------------
 * EPnR uses a toggle mechanism for STAT/DTOG bits:
 * writing 1 to a bit flips it, writing 0 leaves it unchanged.
 * The masks below follow the RM0008 definition of non-toggle bits.
 * -------------------------------------------------------------- */

#define EP_TX_TOG_MASK 0x8FBFu
#define EP_RX_TOG_MASK 0xBF8Fu

static void ep_set_tx_stat(uint8_t ep, uint16_t stat)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)(((cur & EP_TX_TOG_MASK) ^ stat) | 0x8080u);
}

static void ep_set_rx_stat(uint8_t ep, uint16_t stat)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)(((cur & EP_RX_TOG_MASK) ^ stat) | 0x8080u);
}

static void ep_clr_rx_ctr(uint8_t ep)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)((cur & 0x0F8Fu) | 0x0080u);
}

static void ep_clr_tx_ctr(uint8_t ep)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)((cur & 0x8F0Fu) | 0x8000u);
}

static void ep_set_type(uint8_t ep, uint16_t type)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)((cur & 0x898Fu) | type);
}

static void ep_set_addr(uint8_t ep, uint8_t addr)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)((cur & 0x8F80u) | (addr & 0x0Fu));
}

static void ep_clr_tx_dtog(uint8_t ep)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)(cur & 0x8FCFu);
}

static void ep_clr_rx_dtog(uint8_t ep)
{
    uint16_t cur = (uint16_t)USB->EPR[ep];
    USB->EPR[ep] = (uint16_t)(cur & 0xCF8Fu);
}

/* RX_COUNT encoding: <=62 bytes -> 2-byte units, >62 -> 32-byte blocks */
static uint16_t rx_count_bits(uint16_t size)
{
    if (size > 62u) {
        uint16_t n = (uint16_t)(((size - 1u) >> 5) & 0x1Fu);
        return (uint16_t)(0x8000u | (uint16_t)(n << 10));
    }
    return (uint16_t)(((size + 1u) >> 1) << 10);
}

/* ---------------- EP0 control transfers ---------------- */

static void ep0_tx_arm(void)
{
    uint16_t rem = (uint16_t)(ep0_len - ep0_off);
    uint16_t n = rem > 64u ? 64u : rem;
    if (n != 0u) {
        pma_write(EP0_TX, ep0_src + ep0_off, n);
    }
    BT(0, 1) = n;
    ep0_off = (uint16_t)(ep0_off + n);
    ep_set_rx_stat(0, EP_RX_STAT_VALID);
    ep_set_tx_stat(0, EP_TX_STAT_VALID);
}

static void ep0_send(const uint8_t *data, uint16_t len)
{
    ep0_src = data;
    ep0_len = len;
    ep0_off = 0;
    ep0_tx_arm();
}

static void ep0_zlp(void)
{
    ep0_src = ep0_buf;
    ep0_len = 0;
    ep0_off = 0;
    ep0_tx_arm();
}

static void ep0_stall(void)
{
    ep_set_tx_stat(0, EP_TX_STAT_STALL);
    ep_set_rx_stat(0, EP_RX_STAT_STALL);
}

static uint16_t build_string(uint8_t idx)
{
    if (idx == 0u) {
        ep0_buf[0] = 4;
        ep0_buf[1] = 3;
        ep0_buf[2] = 0x09;
        ep0_buf[3] = 0x04;
        return 4;
    }
    if (idx > 3u) {
        return 0;
    }
    const char *s = str_tbl[idx - 1u];
    uint16_t n = (uint16_t)strlen(s);
    if (n > 30u) {
        n = 30;
    }
    ep0_buf[0] = (uint8_t)(2u + 2u * n);
    ep0_buf[1] = 3;
    for (uint16_t i = 0; i < n; i++) {
        ep0_buf[2u + 2u * i] = (uint8_t)s[i];
        ep0_buf[3u + 2u * i] = 0;
    }
    return (uint16_t)(2u + 2u * n);
}

static void usb_configure(void);
static void usb_deconfigure(void);

static void ep0_setup(void)
{
    uint8_t s[8];
    pma_read(EP0_RX, s, 8);
    ep_clr_rx_ctr(0);

    uint8_t bmRT = s[0];
    uint8_t bReq = s[1];
    uint16_t wVal = (uint16_t)(s[2] | ((uint16_t)s[3] << 8));
    uint8_t dType = s[3];
    uint8_t dIdx = s[2];
    uint16_t wLen = (uint16_t)(s[6] | ((uint16_t)s[7] << 8));

    ep0_len = 0;
    ep0_off = 0;
    ep0_stage = 0;
    ep0_addr_pending = 0;

    ep_set_rx_stat(0, EP_RX_STAT_VALID);
    ep_set_tx_stat(0, EP_TX_STAT_NAK);

    if ((bmRT & 0x60u) == 0x00u) { /* standard requests */
        switch (bReq) {
        case 0x06: { /* GET_DESCRIPTOR */
            const uint8_t *p = 0;
            uint16_t n = 0;
            if (dType == 1u) {
                p = dev_desc;
                n = 18;
            } else if (dType == 2u) {
                p = cfg_desc;
                n = (uint16_t)sizeof(cfg_desc);
            } else if (dType == 3u) {
                n = build_string(dIdx);
                p = ep0_buf;
            } else {
                ep0_stall();
                return;
            }
            if (p == 0 || n == 0u) {
                ep0_stall();
                return;
            }
            if (wLen < n) {
                n = wLen;
            }
            ep0_send(p, n);
            return;
        }
        case 0x05: /* SET_ADDRESS (applied after status stage) */
            ep0_addr_new = (uint8_t)(wVal & 0x7Fu);
            ep0_addr_pending = 1;
            ep0_zlp();
            return;
        case 0x09: /* SET_CONFIGURATION */
            if ((wVal & 0xFFu) != 0u) {
                usb_configure();
            } else {
                usb_deconfigure();
            }
            ep0_zlp();
            return;
        case 0x08: /* GET_CONFIGURATION */
            ep0_buf[0] = current_config;
            ep0_send(ep0_buf, 1);
            return;
        case 0x00: /* GET_STATUS */
            ep0_buf[0] = 0;
            ep0_buf[1] = 0;
            ep0_send(ep0_buf, 2);
            return;
        case 0x0A: /* GET_INTERFACE */
            ep0_buf[0] = 0;
            ep0_send(ep0_buf, 1);
            return;
        case 0x0B: /* SET_INTERFACE */
            ep0_zlp();
            return;
        default:
            ep0_stall();
            return;
        }
    } else if ((bmRT & 0x60u) == 0x20u) { /* CDC class requests */
        switch (bReq) {
        case 0x20: /* SET_LINE_CODING: host sends 7 bytes OUT */
            ep0_stage = 2;
            ep_set_rx_stat(0, EP_RX_STAT_VALID);
            return;
        case 0x21: /* GET_LINE_CODING: 115200 8N1 */
            ep0_buf[0] = 0x00;
            ep0_buf[1] = 0xC2;
            ep0_buf[2] = 0x01;
            ep0_buf[3] = 0x00;
            ep0_buf[4] = 0x00;
            ep0_buf[5] = 0x00;
            ep0_buf[6] = 0x08;
            ep0_send(ep0_buf, 7);
            return;
        case 0x22: /* SET_CONTROL_LINE_STATE */
            ep0_zlp();
            return;
        default:
            ep0_stall();
            return;
        }
    } else {
        ep0_stall();
    }
}

static void ep0_on_tx(void)
{
    ep_clr_tx_ctr(0);
    if (ep0_off < ep0_len) {
        ep0_tx_arm();
    } else {
        if (ep0_addr_pending) {
            USB->DADDR = (uint32_t)(USB_DADDR_EF | ep0_addr_new);
            ep0_addr_pending = 0;
        }
        ep0_len = 0;
        ep0_off = 0;
    }
}

static void ep0_on_out(void)
{
    ep_clr_rx_ctr(0);
    if (ep0_stage == 2u) {
        ep0_stage = 3;
        ep0_zlp();
    } else {
        ep0_stage = 0;
    }
}

/* ---------------- EP1 bulk data ---------------- */

static void usb_tx_kick(void)
{
    if (!current_config || tx_busy) {
        return;
    }
    uint16_t avail = (uint16_t)((tx_head - tx_tail) & (TX_RING - 1u));
    if (avail == 0u) {
        return;
    }
    uint16_t n = avail > 64u ? 64u : avail;
    uint8_t pkt[64];
    for (uint16_t i = 0; i < n; i++) {
        pkt[i] = tx_ring[(tx_tail + i) & (TX_RING - 1u)];
    }
    pma_write(EP1_TX, pkt, n);
    BT(1, 1) = n;
    tx_tail = (uint16_t)((tx_tail + n) & (TX_RING - 1u));
    tx_busy = 1;
    ep_set_tx_stat(1, EP_TX_STAT_VALID);
}

static void ep1_on_tx(void)
{
    ep_clr_tx_ctr(1);
    tx_busy = 0;
    usb_tx_kick();
}

static void ep1_on_out(void)
{
    uint16_t cnt = (uint16_t)(BT(1, 3) & 0x03FFu);
    uint8_t tmp[64];
    if (cnt > 64u) {
        cnt = 64u;
    }
    pma_read(EP1_RX, tmp, cnt);
    ep_clr_rx_ctr(1);
    for (uint16_t i = 0; i < cnt; i++) {
        uint16_t nh = (uint16_t)((rx_head + 1u) & (RX_RING - 1u));
        if (nh != rx_tail) {
            rx_ring[rx_head] = tmp[i];
            rx_head = nh;
        }
    }
    ep_set_rx_stat(1, EP_RX_STAT_VALID);
}

/* ---------------- configuration / reset ---------------- */

static void usb_deconfigure(void)
{
    current_config = 0;
    for (uint8_t ep = 1; ep <= 2; ep++) {
        ep_set_tx_stat(ep, EP_STAT_DISABLED);
        ep_set_rx_stat(ep, EP_STAT_DISABLED);
    }
}

static void usb_configure(void)
{
    current_config = 1;
    tx_busy = 0;
    tx_head = tx_tail = 0;
    rx_head = rx_tail = 0;

    /* EP1: bulk, 64B, IN + OUT */
    ep_set_addr(1, 1);
    ep_set_type(1, EP_TYPE_BULK);
    ep_clr_tx_dtog(1);
    ep_clr_rx_dtog(1);
    BT(1, 0) = (uint16_t)(EP1_TX >> 1);
    BT(1, 1) = 0;
    BT(1, 2) = (uint16_t)(EP1_RX >> 1);
    BT(1, 3) = rx_count_bits(64);
    ep_set_rx_stat(1, EP_RX_STAT_VALID);
    ep_set_tx_stat(1, EP_TX_STAT_NAK);

    /* EP2: interrupt IN, 16B (never used, stays NAK) */
    ep_set_addr(2, 2);
    ep_set_type(2, EP_TYPE_INTERRUPT);
    ep_clr_tx_dtog(2);
    BT(2, 0) = (uint16_t)(EP2_TX >> 1);
    BT(2, 1) = 0;
    BT(2, 2) = 0;
    BT(2, 3) = 0;
    ep_set_tx_stat(2, EP_TX_STAT_NAK);
    ep_set_rx_stat(2, EP_RX_STAT_DISABLED);
}

static void usb_reset_state(void)
{
    current_config = 0;
    ep0_len = 0;
    ep0_off = 0;
    ep0_stage = 0;
    ep0_addr_pending = 0;
    tx_busy = 0;
    tx_head = tx_tail = 0;
    rx_head = rx_tail = 0;

    USB->DADDR = USB_DADDR_EF;
    USB->BTABLE = 0;

    ep_set_addr(0, 0);
    ep_set_type(0, EP_TYPE_CONTROL);
    ep_clr_tx_dtog(0);
    ep_clr_rx_dtog(0);
    BT(0, 0) = (uint16_t)(EP0_TX >> 1);
    BT(0, 1) = 0;
    BT(0, 2) = (uint16_t)(EP0_RX >> 1);
    BT(0, 3) = rx_count_bits(64);
    ep_set_tx_stat(0, EP_TX_STAT_NAK);
    ep_set_rx_stat(0, EP_RX_STAT_VALID);

    for (uint8_t ep = 1; ep <= 2; ep++) {
        ep_clr_tx_dtog(ep);
        ep_clr_rx_dtog(ep);
        ep_set_tx_stat(ep, EP_STAT_DISABLED);
        ep_set_rx_stat(ep, EP_STAT_DISABLED);
    }
}

/* ---------------- public API ---------------- */

void usb_cdc_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_AFIOEN;
    RCC->APB1ENR |= RCC_APB1ENR_USBEN;

    /* PA11 (DM), PA12 (DP): floating input */
    GPIOA->CRH = (GPIOA->CRH & ~0x000FF000u) | 0x00044000u;

    for (volatile uint32_t i = 0; i < 20000u; i++) {
        __asm volatile("nop");
    }

    USB->CNTR = USB_CNTR_FRES;
    for (volatile uint32_t i = 0; i < 2000u; i++) {
        __asm volatile("nop");
    }
    USB->CNTR = 0;
    USB->ISTR = 0;
    USB->BTABLE = 0;

    usb_reset_state();

    USB->CNTR = USB_CNTR_CTRM | USB_CNTR_RESETM | USB_CNTR_SUSPM | USB_CNTR_WKUPM |
                USB_CNTR_ERRM | USB_CNTR_PMAOVRM;
    nvic_enable_irq(IRQ_USB_LP);
}

uint8_t usb_cdc_configured(void)
{
    return current_config;
}

void usb_cdc_send(const uint8_t *buf, uint16_t len)
{
    if (!current_config) {
        return;
    }
    irq_disable();
    for (uint16_t i = 0; i < len; i++) {
        uint16_t nh = (uint16_t)((tx_head + 1u) & (TX_RING - 1u));
        if (nh == tx_tail) {
            break;
        }
        tx_ring[tx_head] = buf[i];
        tx_head = nh;
    }
    usb_tx_kick();
    irq_enable();
}

int usb_cdc_read(uint8_t *b)
{
    if (rx_tail == rx_head) {
        return 0;
    }
    *b = rx_ring[rx_tail];
    rx_tail = (uint16_t)((rx_tail + 1u) & (RX_RING - 1u));
    return 1;
}

/* ---------------- interrupt handler ---------------- */

void USB_LP_CAN1_RX0_IRQHandler(void)
{
    uint16_t istr = (uint16_t)USB->ISTR;

    if (istr & USB_ISTR_RESET) {
        USB->ISTR = (uint16_t)~USB_ISTR_RESET;
        usb_reset_state();
    }
    if (istr & USB_ISTR_SUSP) {
        USB->ISTR = (uint16_t)~USB_ISTR_SUSP;
    }
    if (istr & USB_ISTR_WKUP) {
        USB->ISTR = (uint16_t)~USB_ISTR_WKUP;
    }
    if (istr & USB_ISTR_SOF) {
        USB->ISTR = (uint16_t)~USB_ISTR_SOF;
    }
    if (istr & USB_ISTR_ESOF) {
        USB->ISTR = (uint16_t)~USB_ISTR_ESOF;
    }
    if (istr & USB_ISTR_ERR) {
        USB->ISTR = (uint16_t)~USB_ISTR_ERR;
    }
    if (istr & USB_ISTR_PMAOVR) {
        USB->ISTR = (uint16_t)~USB_ISTR_PMAOVR;
    }

    for (uint8_t guard = 0; guard < 8u; guard++) {
        uint8_t did = 0;
        for (uint8_t ep = 0; ep < 3u; ep++) {
            uint16_t epr = (uint16_t)USB->EPR[ep];
            if (epr & EP_RX_CTR) {
                did = 1;
                if (ep == 0u) {
                    if (epr & EP_SETUP) {
                        ep0_setup();
                    } else {
                        ep0_on_out();
                    }
                } else if (ep == 1u) {
                    ep1_on_out();
                } else {
                    ep_clr_rx_ctr(ep);
                }
            }
            if (epr & EP_TX_CTR) {
                did = 1;
                if (ep == 0u) {
                    ep0_on_tx();
                } else if (ep == 1u) {
                    ep1_on_tx();
                } else {
                    ep_clr_tx_ctr(ep);
                }
            }
        }
        if (!did) {
            break;
        }
    }
}
