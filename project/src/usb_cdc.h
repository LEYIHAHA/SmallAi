#ifndef USB_CDC_H
#define USB_CDC_H

#include <stdint.h>

void    usb_cdc_init(void);
uint8_t usb_cdc_configured(void);
void    usb_cdc_send(const uint8_t *buf, uint16_t len);
int     usb_cdc_read(uint8_t *b);

#endif
