/*
 * Serial protocol between the PC (upper computer) and the MCU.
 *
 * PC -> MCU frame (787 bytes):
 *   0xA5 0x5A  <784 bytes pixel data, row-major 28x28, 0..255>  <sum8>
 *   sum8 = (0xA5 + 0x5A + sum(pixels)) & 0xFF
 *
 * PC -> MCU ping: single byte '?' (0x3F)
 *
 * MCU -> PC reply to a frame (11 bytes):
 *   0x5A 0xA5  id0 p0  id1 p1  id2 p2  time_lo time_hi  sum8
 *   idN: class index 0..35 (0-9 digits, 10..35 = a..z)
 *   pN : softmax probability in percent (0..100)
 *   time: inference time in ms (little endian)
 *
 * MCU -> PC reply to ping (6 bytes):  0x5A 0xA5 'P' 'O' 'N' 'G'
 */
#include "stm32f103.h"
#include "proto.h"
#include "uart.h"
#include "usb_cdc.h"
#include "model.h"
#include "model_data.h"

/* exp(x) for x <= 0 (avoids linking libm on the MCU) */
static float exp_neg(float x)
{
    if (x < -18.0f) {
        return 0.0f;
    }
    float t = x * 1.44269504f;
    int k = (int)t;
    if ((float)k > t) {
        k--;
    }
    float r = x - (float)k * 0.69314718f;
    float p = 1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f + r * (0.04166667f +
              r * (0.00833333f + r * 0.00138889f)))));
    union {
        uint32_t u;
        float f;
    } sc;
    sc.u = (uint32_t)(k + 127) << 23;
    return p * sc.f;
}

#define HDR1 0xA5u
#define HDR2 0x5Au

static uint8_t frame[MODEL_IN_PIX];
static uint16_t fidx;
static uint8_t fsum;
static uint8_t fstate;
static volatile uint8_t frame_ready;
static volatile uint8_t frame_src;
volatile uint32_t g_last_activity_cyc;

void proto_init(void)
{
    fstate = 0;
    fidx = 0;
    frame_ready = 0;
}

static void send_reply(const uint8_t *buf, uint16_t len, uint8_t src)
{
    if (src == SRC_USB) {
        usb_cdc_send(buf, len);
    } else {
        uart_write(buf, len);
    }
}

void proto_rx_byte(uint8_t b, uint8_t src)
{
    if (frame_ready) {
        return;
    }
    switch (fstate) {
    case 0:
        if (b == HDR1) {
            fstate = 1;
        } else if (b == '?') {
            static const uint8_t pong[6] = {0x5A, 0xA5, 'P', 'O', 'N', 'G'};
            send_reply(pong, 6, src);
        }
        break;
    case 1:
        if (b == HDR2) {
            fstate = 2;
            fidx = 0;
            fsum = (uint8_t)(HDR1 + HDR2);
        } else if (b != HDR1) {
            fstate = 0;
        }
        break;
    case 2:
        if (fidx < MODEL_IN_PIX) {
            frame[fidx++] = b;
            fsum = (uint8_t)(fsum + b);
        } else {
            if (b == fsum) {
                frame_src = src;
                frame_ready = 1;
            }
            fstate = 0;
        }
        break;
    default:
        fstate = 0;
        break;
    }
}

void proto_poll(void)
{
    if (!frame_ready) {
        return;
    }
    uint8_t src = frame_src;

    int8_t logits[MODEL_NCLS];
    uint32_t t0 = DWT_CYCCNT;
    model_infer(frame, logits);
    uint32_t cyc = DWT_CYCCNT - t0;
    uint16_t ms = (uint16_t)((cyc / 72u + 500u) / 1000u);

    /* softmax (float, only 36 classes) */
    float ex[MODEL_NCLS];
    float mx = -1e30f;
    for (int i = 0; i < MODEL_NCLS; i++) {
        float v = (float)logits[i] * MODEL_OUT_SCALE;
        ex[i] = v;
        if (v > mx) {
            mx = v;
        }
    }
    float sum = 0.0f;
    for (int i = 0; i < MODEL_NCLS; i++) {
        ex[i] = exp_neg(ex[i] - mx);
        sum += ex[i];
    }

    int i0 = -1, i1 = -1, i2 = -1;
    float v0 = -1.0f, v1 = -1.0f, v2 = -1.0f;
    for (int i = 0; i < MODEL_NCLS; i++) {
        float p = ex[i] / sum;
        if (p > v0) {
            i2 = i1; v2 = v1;
            i1 = i0; v1 = v0;
            i0 = i; v0 = p;
        } else if (p > v1) {
            i2 = i1; v2 = v1;
            i1 = i; v1 = p;
        } else if (p > v2) {
            i2 = i; v2 = p;
        }
    }

    uint8_t r[11];
    r[0] = 0x5A;
    r[1] = 0xA5;
    r[2] = (uint8_t)i0;
    r[3] = (uint8_t)(v0 * 100.0f + 0.5f);
    r[4] = (uint8_t)i1;
    r[5] = (uint8_t)(v1 * 100.0f + 0.5f);
    r[6] = (uint8_t)i2;
    r[7] = (uint8_t)(v2 * 100.0f + 0.5f);
    r[8] = (uint8_t)(ms & 0xFFu);
    r[9] = (uint8_t)(ms >> 8);
    uint8_t cs = 0;
    for (int i = 0; i < 10; i++) {
        cs = (uint8_t)(cs + r[i]);
    }
    r[10] = cs;

    send_reply(r, 11, src);
    g_last_activity_cyc = DWT_CYCCNT;
    frame_ready = 0;
}
