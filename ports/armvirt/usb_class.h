#ifndef AV_USB_CLASS_H
#define AV_USB_CLASS_H
#include <stddef.h>
#include <stdint.h>
enum { AV_KEYBOARD=1, AV_MOUSE=2, AV_STORAGE=3, AV_USB_DATA=4096 };
enum { AV_USB_CONFIGURE=1, AV_USB_BOOT_PROTOCOL=2, AV_USB_IDLE=3, AV_USB_REPORT=4,
       AV_USB_READY=5, AV_USB_CAPACITY=6, AV_USB_READ=7 };
struct av_usb_ep { uint8_t address,type,interval,burst; uint16_t packet,esit; };
struct av_usb_recipe {
    struct av_usb_ep in,out;
    uint8_t kind,config,iface,report,count,ops[4];
};
struct av_usb_read { uint32_t lba,bytes; };
int av_usb_build(const uint8_t *,size_t,unsigned speed,struct av_usb_recipe *);
int av_usb_verify(const uint8_t *,size_t,unsigned speed,const struct av_usb_recipe *);
unsigned av_usb_dci(const struct av_usb_ep *);
int av_usb_media(const uint8_t cap[8],struct av_usb_read ops[2]);
int av_usb_cdb(unsigned op,const struct av_usb_read *,uint8_t cbw[31],uint32_t tag);
#endif
