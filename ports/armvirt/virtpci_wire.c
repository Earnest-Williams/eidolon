#include "virtpci_wire.h"
#include "peripheral.h"

static uint32_t le32(const uint8_t *p) {
    return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}

int av_virtpci_decode(const uint8_t cfg[256],unsigned kind,const struct av_pci_bar bars[6],
                      struct av_virtpci *out) {
    if (kind!=AV_BLK && kind!=AV_RNG) return 0;
    struct av_region areas[5]={{0,0}};
    uint32_t multiplier=0;
    uint64_t seen=0;
    for (unsigned o=cfg[0x34];o;o=cfg[o+1]) {
        if (o<0x40 || o>0xfc || (o&3) || (seen&(UINT64_C(1)<<(o/4)))) return 0;
        seen|=UINT64_C(1)<<(o/4);
        if (cfg[o]!=9) continue;
        unsigned len=cfg[o+2], type=cfg[o+3];
        if (type<1 || type>4) continue;
        if (len<(type==2?20u:16u) || len>256-o || areas[type].address) return 0;
        unsigned bar=cfg[o+4];
        uint64_t rel=le32(cfg+o+8), n=le32(cfg+o+12);
        if (bar>=6 || !bars[bar].address || rel>bars[bar].size || n>bars[bar].size-rel ||
            bars[bar].address>UINT64_MAX-bars[bar].size) return 0;
        uint64_t a=bars[bar].address+rel;
        unsigned align=type==2?2u:type==3?1u:4u;
        unsigned min=type==1?56u:type==2?2u:type==3?1u:kind==AV_BLK?24u:0u;
        if (a%align || n<min) return 0;
        for (unsigned i=1;i<5;++i)
            if (n && areas[i].length && a<areas[i].address+areas[i].length && areas[i].address<a+n)
                return 0;
        areas[type]=(struct av_region){a,(uint32_t)n};
        if (type==2) multiplier=le32(cfg+o+16);
    }
    if (!areas[1].address || !areas[2].address || !areas[3].address || (kind==AV_BLK && !areas[4].address))
        return 0;
    *out=(struct av_virtpci){areas[1],areas[2],areas[3],areas[4],multiplier};
    return 1;
}
