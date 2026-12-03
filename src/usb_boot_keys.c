#include "usb_boot_keys.h"

static const uint16_t key[128]={
    [0x04]=0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
    0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c,
    [0x1e]=0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,
    [0x28]=0x1c,0x01,0x0e,0x0f,0x39,0x0c,0x0d,0x1a,0x1b,0x2b,0x2b,0x27,
    0x28,0x29,0x33,0x34,0x35,0x3a,
    [0x3a]=0x3b,0x3c,0x3d,0x3e,0x3f,0x40,0x41,0x42,0x43,0x44,0x57,0x58,0x137,0x46,
    [0x49]=0x152,0x147,0x149,0x153,0x14f,0x151,0x14d,0x14b,0x150,0x148,
    [0x53]=0x45,0x135,0x37,0x4a,0x4e,0x11c,0x4f,0x50,0x51,0x4b,0x4c,0x4d,
    0x47,0x48,0x49,0x52,0x53,0x56,0x15d
};
static const uint16_t mod[8]={0x1d,0x2a,0x38,0x15b,0x11d,0x36,0x138,0x15c};

static int holds(const uint8_t *r,unsigned end,uint16_t k) {
    for(unsigned i=2;i<end;i++)
        if(r[i]<128 && key[r[i]]==k) return 1;
    return 0;
}
int usb_boot_update(usb_boot_keys *s,const uint8_t r[USB_BOOT_REPORT],usb_key_fn emit,void *arg) {
    for(unsigned i=2;i<USB_BOOT_REPORT;i++) if(r[i] && r[i]<4) return 0;
    for(unsigned i=2;i<USB_BOOT_REPORT;i++) {
        const unsigned u=s->held[i];
        if(u<128 && key[u] && !holds(s->held,i,key[u]) && !holds(r,USB_BOOT_REPORT,key[u]))
            emit(arg,key[u],0);
    }
    const unsigned changed=s->held[0]^r[0];
    for(unsigned i=0;i<8;i++) if(changed&(1u<<i)) emit(arg,mod[i],!!(r[0]&(1u<<i)));
    for(unsigned i=2;i<USB_BOOT_REPORT;i++) {
        const unsigned u=r[i];
        if(u<128 && key[u] && !holds(r,i,key[u]) && !holds(s->held,USB_BOOT_REPORT,key[u]))
            emit(arg,key[u],1);
    }
    for(unsigned i=0;i<USB_BOOT_REPORT;i++) s->held[i]=r[i];
    return 1;
}

static unsigned le16(const volatile uint8_t *p) { return p[0]|((unsigned)p[1]<<8); }

/* Deliberately restrictive: one configuration, one interface, alternate
   zero, one interrupt-IN endpoint and a HID report descriptor. */
int usb_boot_recipe(const volatile uint8_t *data,unsigned n,unsigned speed,usb_boot_ep *e) {
    if(speed<1 || speed>3 || n<9 || n>4096 || data[0]!=9 || data[1]!=2 || le16(data+2)!=n ||
       data[4]!=1 || !data[5]) return 0;
    *e=(usb_boot_ep){.config=data[5]};
    unsigned iface=0,hid=0;
    for(unsigned at=9;at<n;) {
        if(n-at<2) return 0;
        const volatile uint8_t *p=data+at;
        const unsigned l=p[0],t=p[1];
        if(l<2 || l>n-at) return 0;
        if(t==4) {
            if(iface || l!=9 || p[3] || p[4]!=1 || p[5]!=3 || p[6]!=1 || p[7]!=1) return 0;
            e->iface=p[2]; iface=1;
        } else if(t==0x21) {
            if(!iface || hid || e->address || l!=9 || p[5]!=1 || p[6]!=0x22 || !le16(p+7)) return 0;
            hid=1;
        } else if(t==5) {
            if(!iface || !hid || e->address || l!=7 || (p[2]&0xf0)!=0x80 || !(p[2]&15) ||
               p[3]!=3 || !p[6]) return 0;
            const unsigned size=le16(p+4), span=p[6];
            if(size<USB_BOOT_REPORT || size>(speed==2?8u:speed==1?64u:1024u) ||
               (speed==3 && span>16)) return 0;
            unsigned interval=0;
            if(speed==3) interval=span-1;
            else for(unsigned u=span*8;u>1;u>>=1) ++interval;
            e->address=p[2]; e->packet=size; e->interval=interval;
        } else if(t==1 || t==2) return 0;
        at+=l;
    }
    return e->address!=0;
}
