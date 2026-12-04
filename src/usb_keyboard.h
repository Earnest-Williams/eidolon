#ifndef EIDOLON_USB_KEYBOARD_H
#define EIDOLON_USB_KEYBOARD_H
#include "usb_boot_keys.h"
enum usb_keyboard_state { USB_KEY_NONE, USB_KEY_READY, USB_KEY_REFUSED, USB_KEY_QUARANTINED };
/* One QEMU xHCI controller, one directly connected USB 2 boot keyboard.
   Call after firmware exit with the PCI/config and identity map exclusive. */
enum usb_keyboard_state usb_keyboard_init(int (*outside_ram)(uint64_t,uint64_t));
/* No waits in the normal path. 1 = complete report, 0 = no report,
   -1 = the live device was stopped; release its remembered keys. */
int usb_keyboard_poll(uint8_t report[USB_BOOT_REPORT]);
int usb_keyboard_active(void);
/* The bound keyboard's service period in ns, or 0 with no keyboard. */
uint64_t usb_keyboard_period_ns(void);
#endif
