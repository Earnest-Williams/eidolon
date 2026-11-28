#ifndef AV_USBDESC_H
#define AV_USBDESC_H
#include <stddef.h>
#include <stdint.h>
unsigned av_usb16(const uint8_t *);
int av_usb_device(const uint8_t *,size_t,unsigned speed);
int av_usb_config(const uint8_t *,size_t);
#endif
