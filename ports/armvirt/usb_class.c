#include "usb_class.h"
#include "usbdesc.h"

unsigned av_usb_dci(const struct av_usb_ep *e) {
    return (e->address&15u)*2+((e->address>>7)&1u);
}
static unsigned log2floor(unsigned n) {
    unsigned x=0;
    while (n>1) { n>>=1; ++x; }
    return x;
}
static int endpoint(const uint8_t *p,size_t remain,unsigned speed,struct av_usb_ep *e) {
    unsigned type=p[3]&3u, max=av_usb16(p+4), packet=max&0x7ff;
    if (type!=2 && type!=3) return 0;
    if (!packet || (max&~0x7ffu) || packet>1024) return 0;
    unsigned interval=0,burst=0,esit=0;
    if (speed==4) {
        if (remain<p[0]+6u || p[p[0]]!=6 || p[p[0]+1]!=0x30 || p[p[0]+2]>15) return 0;
        burst=p[p[0]+2];
        if (type==3) {
            esit=av_usb16(p+p[0]+4);
            if (p[p[0]+3] || !esit || esit>packet*(burst+1)) return 0;
        }
    } else if (speed<1 || speed>3) return 0;
    if (type==2) {
        if (speed==2 || (speed==3 && packet!=512) || (speed==4 && packet!=1024) ||
            (speed==1 && packet!=8 && packet!=16 && packet!=32 && packet!=64)) return 0;
    } else {
        unsigned b=p[6];
        if (!b || (speed>=3 && b>16) || (speed==2 && packet>8) || (speed==1 && packet>64)) return 0;
        interval=speed>=3?b-1:log2floor(8*b);
        if (speed<4) esit=packet;
    }
    *e=(struct av_usb_ep){p[2],type,interval,burst,packet,esit};
    return 1;
}
static int facts(const uint8_t *p,size_t n,unsigned speed,struct av_usb_recipe *r) {
    if (!av_usb_config(p,n) || p[4]!=1) return 0;
    *r=(struct av_usb_recipe){.config=p[5]};
    unsigned interfaces=0;
    for (size_t at=9;at<n;at+=p[at]) {
        const uint8_t *q=p+at;
        if (q[1]==4) {
            if (++interfaces!=1 || q[3]) return 0;
            r->iface=q[2];
            if (q[5]==3 && q[6]==1 && q[7]==1 && q[4]==1) r->kind=AV_KEYBOARD;
            if (q[5]==3 && q[6]==1 && q[7]==2 && q[4]==1) r->kind=AV_MOUSE;
            if (q[5]==8 && q[6]==6 && q[7]==0x50 && q[4]==2) r->kind=AV_STORAGE;
        } else if (q[1]==5) {
            struct av_usb_ep *ep=q[2]&128?&r->in:&r->out;
            if (ep->address || !endpoint(q,n-at,speed,ep)) return 0;
        }
    }
    if (r->kind==AV_STORAGE)
        return r->in.type==2 && r->out.type==2;
    if (r->kind==AV_KEYBOARD || r->kind==AV_MOUSE) {
        r->report=r->kind==AV_KEYBOARD?8:3;
        return r->in.type==3 && !r->out.address && r->in.packet>=r->report &&
               r->in.esit>=r->report;
    }
    return 0;
}
int av_usb_build(const uint8_t *p,size_t n,unsigned speed,struct av_usb_recipe *r) {
    if (!facts(p,n,speed,r)) return 0;
    r->ops[r->count++]=AV_USB_CONFIGURE;
    if (r->kind==AV_STORAGE) {
        r->ops[r->count++]=AV_USB_READY;
        r->ops[r->count++]=AV_USB_CAPACITY;
        r->ops[r->count++]=AV_USB_READ;
    } else {
        r->ops[r->count++]=AV_USB_BOOT_PROTOCOL;
        if (r->kind==AV_KEYBOARD) r->ops[r->count++]=AV_USB_IDLE;
        r->ops[r->count++]=AV_USB_REPORT;
    }
    return 1;
}
static int equalep(const struct av_usb_ep *a,const struct av_usb_ep *b) {
    return a->address==b->address && a->type==b->type && a->interval==b->interval &&
           a->burst==b->burst && a->packet==b->packet && a->esit==b->esit;
}
int av_usb_verify(const uint8_t *p,size_t n,unsigned speed,const struct av_usb_recipe *r) {
    struct av_usb_recipe f;
    if (!facts(p,n,speed,&f) || f.kind!=r->kind || f.config!=r->config || f.iface!=r->iface ||
        f.report!=r->report || !equalep(&f.in,&r->in) || !equalep(&f.out,&r->out) ||
        r->ops[0]!=AV_USB_CONFIGURE) return 0;
    if (r->kind==AV_STORAGE)
        return r->count==4 && r->ops[1]==AV_USB_READY && r->ops[2]==AV_USB_CAPACITY && r->ops[3]==AV_USB_READ;
    if (r->ops[1]!=AV_USB_BOOT_PROTOCOL) return 0;
    return r->kind==AV_KEYBOARD ?
        r->count==4 && r->ops[2]==AV_USB_IDLE && r->ops[3]==AV_USB_REPORT :
        r->count==3 && r->ops[2]==AV_USB_REPORT && !r->ops[3];
}
static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}
static int block_size(uint32_t v) { return v>=512 && v<=AV_USB_DATA && !(v&(v-1)); }
int av_usb_media(const uint8_t cap[8],struct av_usb_read ops[2]) {
    uint32_t end=be32(cap),bytes=be32(cap+4);
    if (end==UINT32_MAX || !block_size(bytes)) return 0;
    ops[0]=(struct av_usb_read){0,bytes}; ops[1]=(struct av_usb_read){end,bytes};
    return 1;
}
int av_usb_cdb(unsigned op,const struct av_usb_read *r,uint8_t cbw[31],uint32_t tag) {
    unsigned bytes,cdb;
    switch (op) {
        case 0x00: bytes=0; cdb=6; break; /* TEST UNIT READY */
        case 0x03: bytes=18; cdb=6; break; /* REQUEST SENSE */
        case 0x25: bytes=8; cdb=10; break; /* READ CAPACITY(10) */
        case 0x28: if (!r || !block_size(r->bytes)) return 0;
            bytes=r->bytes; cdb=10; break;  /* READ(10), one block */
        default: return 0;
    }
    for (unsigned i=0;i<31;++i) cbw[i]=0;
    cbw[0]=0x55; cbw[1]=0x53; cbw[2]=0x42; cbw[3]=0x43;
    for (unsigned i=0;i<4;++i) {
        cbw[4+i]=(uint8_t)(tag>>(8*i)); cbw[8+i]=(uint8_t)(bytes>>(8*i));
    }
    cbw[12]=bytes?128:0;
    cbw[14]=cdb; cbw[15]=op;
    if (op==3) cbw[19]=18;
    if (op==0x28) {
        for (unsigned i=0;i<4;++i) cbw[17+i]=(uint8_t)(r->lba>>(24-8*i));
        cbw[23]=1;
    }
    return 1;
}
