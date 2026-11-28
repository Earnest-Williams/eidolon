#include "usb_class.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t seed=0x9531de30;
static uint32_t random32(void) { seed^=seed<<13; seed^=seed>>17; return seed^=seed<<5; }

static const uint8_t keyboard[]={
    9,2,34,0,1,1,0,0x80,50,
    9,4,0,0,1,3,1,1,0,
    9,0x21,0x11,1,0,1,0x22,63,0,
    7,5,0x81,3,8,0,7,
};
static const uint8_t storage[]={
    9,2,44,0,1,1,0,0x80,50,
    9,4,0,0,2,8,6,0x50,0,
    7,5,0x81,2,0,4,0,6,0x30,15,0,0,0,
    7,5,0x02,2,0,4,0,6,0x30,15,0,0,0
};
static void sound(const struct av_usb_recipe *r) {
    assert(r->config && (r->in.address&0x80) && av_usb_dci(&r->in)>1 && av_usb_dci(&r->in)<=31);
    assert(r->ops[0]==AV_USB_CONFIGURE);
    assert(r->in.packet && r->in.packet<=1024 && r->in.interval<=15 && r->in.burst<=15);
    if (r->kind==AV_STORAGE) {
        assert(r->in.type==2 && r->out.type==2 && !(r->out.address&0x80));
        assert(av_usb_dci(&r->out)>=2 && av_usb_dci(&r->out)<=30);
        assert(r->out.packet && r->out.packet<=1024 && r->out.burst<=15 && !r->report);
        assert(r->count==4 && r->ops[1]==AV_USB_READY && r->ops[2]==AV_USB_CAPACITY && r->ops[3]==AV_USB_READ);
    } else {
        assert(!r->out.address && r->in.type==3 && r->ops[1]==AV_USB_BOOT_PROTOCOL);
        assert(r->report<=r->in.packet && r->report<=r->in.esit);
        if (r->kind==AV_KEYBOARD) {
            assert(r->count==4 && r->report==8 && r->ops[2]==AV_USB_IDLE && r->ops[3]==AV_USB_REPORT);
        } else {
            assert(r->kind==AV_MOUSE && r->count==3 && r->report==3 && r->ops[2]==AV_USB_REPORT && !r->ops[3]);
        }
    }
}

int main(void) {
    struct av_usb_recipe base[2];
    assert(av_usb_build(keyboard,sizeof(keyboard),3,&base[0]));
    assert(av_usb_build(storage,sizeof(storage),4,&base[1]));
    uint8_t data[sizeof(storage)];
    memcpy(data,keyboard,sizeof(keyboard)); data[29]=0x85; data[33]=5;
    assert(av_usb_build(data,sizeof(keyboard),3,&base[0]));
    assert(base[0].in.address==0x85 && base[0].in.interval==4 && av_usb_dci(&base[0].in)==11);
    assert(!av_usb_verify(keyboard,sizeof(keyboard),3,&base[0]));
    assert(av_usb_build(keyboard,sizeof(keyboard),3,&base[0]));
    memcpy(data,keyboard,sizeof(keyboard)); data[16]=2;
    struct av_usb_recipe tmp;
    assert(av_usb_build(data,sizeof(keyboard),3,&tmp) && tmp.kind==AV_MOUSE);
    tmp.ops[2]=99; assert(!av_usb_verify(data,sizeof(keyboard),3,&tmp));
    memcpy(data,storage,sizeof(storage)); data[18+7+2]=16;
    assert(!av_usb_build(data,sizeof(data),4,&tmp));

    unsigned usb_ok=0, media_ok=0;
    for (unsigned i=0;i<200000;++i) {
        unsigned j=i&1;
        const uint8_t *raw=j?storage:keyboard;
        size_t len=j?sizeof(storage):sizeof(keyboard);
        unsigned speed=j?4:3;
        memcpy(data,raw,len);
        tmp=base[j];
        if (i%3==0) {
            for (unsigned k=0;k<1+(i%6);++k) data[random32()%len]^=(uint8_t)(1u<<(random32()%8));
            if (i%9==0) len=random32()%(len+1);
            if (av_usb_build(data,len,speed,&tmp)) {
                assert(av_usb_verify(data,len,speed,&tmp)); sound(&tmp); ++usb_ok;
            }
        } else {
            uint8_t *bin=(uint8_t *)&tmp;
            for (unsigned k=0;k<1+(i%4);++k) bin[random32()%sizeof(tmp)]^=(uint8_t)(1u<<(random32()%8));
            if (av_usb_verify(raw,len,speed,&tmp)) { sound(&tmp); ++usb_ok; }
        }

        uint8_t cap[]={0,0,0,0xff,0,0,2,0};
        struct av_usb_read read[2];
        uint8_t cbw[31];
        for (unsigned k=0;k<i%4;++k) cap[random32()%8]^=(uint8_t)(1u<<(random32()%8));
        if (av_usb_media(cap,read)) {
            for (unsigned q=0;q<2;++q) {
                assert(read[q].bytes>=512 && read[q].bytes<=4096 && !(read[q].bytes&(read[q].bytes-1)));
                assert(av_usb_cdb(0x28,&read[q],cbw,i));
                assert(!cbw[13] && cbw[12]==128 && cbw[14]==10 && cbw[15]==0x28 && cbw[23]==1);
            }
            assert(read[0].lba==0 && read[1].lba!=UINT32_MAX);
            ++media_ok;
        }
        unsigned opcode=i&255u;
        if (av_usb_cdb(opcode,0,cbw,i))
            assert((opcode==0 || opcode==3 || opcode==0x25) && cbw[15]==opcode);
    }
    printf("200000 descriptor/recipe and 200000 media/command cases; %u and %u accepted safely\n",usb_ok,media_ok);
}
