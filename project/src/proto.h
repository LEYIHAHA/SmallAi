#ifndef PROTO_H
#define PROTO_H

#include <stdint.h>

void proto_init(void);
void proto_rx_byte(uint8_t b, uint8_t src);
void proto_poll(void);

extern volatile uint32_t g_last_activity_cyc;

#endif
