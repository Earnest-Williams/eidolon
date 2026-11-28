#include "usbdesc.h"

unsigned av_usb16(const uint8_t *p) { return p[0]|((unsigned)p[1]<<8); }
int av_usb_device(const uint8_t *p,size_t n,unsigned speed) {
    if (n!=18 || p[0]!=18 || p[1]!=1 || !p[17] || p[17]>4) return 0;
    unsigned m=p[7];
    if (speed==4) return m==9;
    if (speed==3) return m==64;
    if (speed==2) return m==8;
    return speed==1 && (m==8 || m==16 || m==32 || m==64);
}

int av_usb_config(const uint8_t *p,size_t n) {
    if (n<9 || n>4096 || p[0]!=9 || p[1]!=2 || av_usb16(p+2)!=n || !p[4] || !p[5]) return 0;
    uint8_t settings[256][32]={{0}};
    unsigned visible=0, remaining=0, endpoints=0, in_iface=0, last=0;
    for (size_t off=9;off<n;) {
        if (n-off<2 || p[off]<2 || p[off]>n-off) return 0;
        unsigned len=p[off],type=p[off+1];
        const uint8_t *q=p+off;
        if (type==4) {
            if (len<9 || remaining) return 0;
            unsigned id=q[2], alt=q[3];
            unsigned bit=1u<<(alt%8);
            if (settings[id][alt/8]&bit) return 0;
            settings[id][alt/8]|=bit;
            visible+=!alt;
            remaining=q[4]; endpoints=0; in_iface=1;
        } else if (type==5) {
            if (len<7 || !in_iface || !remaining || !(q[2]&15u) || (q[2]&0x70) ||
                !(av_usb16(q+4)&0x7ff)) return 0;
            unsigned bit=1u<<((q[2]&15u)+((q[2]&0x80)?16:0));
            if (endpoints&bit) return 0;
            endpoints|=bit; --remaining;
        } else if (type==1 || type==2 || (type==0x30 && (len<6 || last!=5))) return 0;
        last=type;
        off+=len;
    }
    if (remaining || visible!=p[4]) return 0;
    for (unsigned i=0;i<256;++i) if (!(settings[i][0]&1u)) {
        for (unsigned j=0;j<32;++j) if (settings[i][j]) return 0;
    }
    return 1;
}
