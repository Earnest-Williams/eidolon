#include "peripheral.h"
#include "usbdesc.h"
#include "virtpci_wire.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s=0x6bd0d418;
static uint32_t rng(void) { s^=s<<13; s^=s>>17; return s^=s<<5; }
static void out32(uint8_t *p,uint32_t n) { for (unsigned i=0;i<4;++i) p[i]=(uint8_t)(n>>(8*i)); }
static void cap(uint8_t *p,unsigned next,unsigned type,unsigned off,unsigned len) {
    p[0]=9; p[1]=next; p[2]=type==2?20:16; p[3]=type; p[4]=4;
    out32(p+8,off); out32(p+12,len);
}
static void pci_safe(const struct av_virtpci *p,const struct av_pci_bar *b) {
    const struct av_region r[]={p->common,p->notify,p->isr,p->device};
    assert(r[0].length>=56 && r[1].length>=2 && r[2].length && r[3].length>=24);
    for (unsigned i=0;i<4;++i) {
        int inside=0;
        unsigned align=i==1?2u:i==2?1u:4u;
        assert(!(r[i].address%align));
        for (unsigned j=0;j<6;++j) {
            if (!b[j].address || b[j].address>UINT64_MAX-b[j].size ||
                r[i].address<b[j].address || r[i].address-b[j].address>b[j].size) continue;
            if (r[i].length<=b[j].size-(r[i].address-b[j].address)) inside=1;
        }
        assert(inside);
        for (unsigned j=0;j<i;++j)
            assert(r[i].address>=r[j].address+r[j].length || r[j].address>=r[i].address+r[i].length);
    }
}
static void usb_safe(const uint8_t *p,size_t n) {
    assert(n>=9 && n<=4096 && p[0]==9 && p[1]==2 && av_usb16(p+2)==n);
    unsigned ifaces=0,pending=0;
    size_t off=9;
    while (off<n) {
        assert(n-off>=2);
        unsigned k=p[off], type=p[off+1];
        assert(k>=2 && k<=n-off);
        if (type==4) {
            assert(k>=9 && !pending);
            ifaces+=!p[off+3]; pending=p[off+4];
        } else if (type==5) {
            assert(k>=7 && pending>0); --pending;
        }
        off+=k;
    }
    assert(off==n && ifaces==p[4] && !pending);
}
int main(void) {
    const uint8_t storage[]={
        9,2,44,0,1,1,0,0x80,50,
        9,4,0,0,2,8,6,0x50,0,
        7,5,0x81,2,0,4,0,6,0x30,15,0,0,0,
        7,5,0x02,2,0,4,0,6,0x30,15,0,0,0
    };
    const uint8_t dev[]={18,1,0,3,0,0,0,9,0xf4,0x46,1,0,0,0,0,0,0,1};
    assert(av_usb_device(dev,sizeof(dev),4) && !av_usb_device(dev,sizeof(dev)-1,4));
    assert(av_usb_config(storage,sizeof(storage)));
    assert(!av_usb_config(storage,sizeof(storage)-1));
    uint8_t baseline[256]={0}; baseline[0x34]=0x40;
    cap(baseline+0x40,0x54,1,0,0x1000);
    cap(baseline+0x54,0x68,2,0x1000,0x1000);
    out32(baseline+0x64,4);
    cap(baseline+0x68,0x78,3,0x2000,0x1000);
    cap(baseline+0x78,0,4,0x3000,0x1000);
    const struct av_pci_bar bars[6]={[4]={0x10000000,0x4000}};
    struct av_virtpci p;
    assert(av_virtpci_decode(baseline,AV_BLK,bars,&p));
    assert(p.common.address==0x10000000 && p.notify.address==0x10001000 && p.multiplier==4);
    uint8_t cfg[256]; memcpy(cfg,baseline,256); cfg[0x79]=0x40;
    assert(!av_virtpci_decode(cfg,AV_BLK,bars,&p));
    memcpy(cfg,baseline,256); out32(cfg+0x5c,0x800);
    assert(!av_virtpci_decode(cfg,AV_BLK,bars,&p));
    unsigned pci_ok=0, usb_ok=0;
    for (unsigned i=0;i<150000;++i) {
        struct av_pci_bar b[6]; memcpy(b,bars,sizeof(b)); memcpy(cfg,baseline,256);
        uint8_t usb[sizeof(storage)]; memcpy(usb,storage,sizeof(usb)); size_t n=sizeof(usb);
        if (i%3==0) n=rng()%(sizeof(usb)+1);
        if (i%5==0) b[4].size=rng()&0x7fff;
        if (i%7==0) b[4].address=UINT64_MAX-(rng()&0x7fff);
        unsigned count=1+(rng()%6);
        const unsigned target[]={0x34,0x40,0x41,0x42,0x43,0x44,0x48,0x4c,0x55,0x57,0x78,0x79};
        while (count--) {
            unsigned a=rng()%256;
            if (i&1) a=target[rng()%(sizeof(target)/sizeof(*target))];
            cfg[a]^=(uint8_t)(1u<<(rng()%8));
            unsigned q=rng()%sizeof(usb);
            usb[q]^=(uint8_t)(1u<<(rng()%8));
        }
        if (av_virtpci_decode(cfg,AV_BLK,b,&p)) { pci_safe(&p,b); ++pci_ok; }
        if (av_usb_config(usb,n)) { usb_safe(usb,n); ++usb_ok; }
    }
    printf("150000 PCI capability and 150000 USB descriptor cases; %u and %u accepted safely\n",pci_ok,usb_ok);
}
