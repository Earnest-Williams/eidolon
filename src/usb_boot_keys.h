#ifndef EIDOLON_USB_BOOT_KEYS_H
#define EIDOLON_USB_BOOT_KEYS_H
#include <stdint.h>
enum { USB_BOOT_REPORT=8 };
typedef struct { uint8_t held[USB_BOOT_REPORT]; } usb_boot_keys;
typedef void (*usb_key_fn)(void *,uint16_t,int);
/* Translate one complete HID boot report to the console's set-1 key space.
   Error/rollover reports preserve the last valid state. */
int usb_boot_update(usb_boot_keys *,const uint8_t [USB_BOOT_REPORT],usb_key_fn,void *);
typedef struct { unsigned config,iface,address,packet,interval; } usb_boot_ep;
int usb_boot_recipe(const volatile uint8_t *,unsigned,unsigned,usb_boot_ep *);
#endif
