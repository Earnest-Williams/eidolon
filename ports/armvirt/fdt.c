#include "fdt.h"

uint32_t av_be32(const uint8_t *p) {
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}
static uint32_t terminator(const uint8_t *p,uint32_t n) {
    for (uint32_t i=0;i<n;++i) if (!p[i]) return i;
    return n;
}
static int segment(uint32_t total,uint32_t off,uint32_t len) {
    return off>=40 && off<=total && len<=total-off;
}
static int item_name(const uint8_t *p,uint32_t n,int node) {
    if (n>127 || (!node && n==0)) return 0;
    for (uint32_t i=0;i<n;++i)
        if (p[i]<33 || p[i]>126 || p[i]=='/') return 0;
    return 1;
}
int av_fdt(const uint8_t *b,size_t capacity,av_event_fn fn,void *ctx) {
    if (!b || capacity<40 || av_be32(b)!=0xd00dfeedu) return 0;
    const uint32_t total=av_be32(b+4), so=av_be32(b+8), no=av_be32(b+12), ro=av_be32(b+16);
    const uint32_t nl=av_be32(b+32), sl=av_be32(b+36);
    if (total>capacity || total>2097152 || av_be32(b+20)<17 || av_be32(b+24)>17 ||
        !segment(total,so,sl) || !segment(total,no,nl) || !segment(total,ro,16) ||
        so%4 || sl%4 || ro%8 || ro>=so || so+sl>no) return 0;
    uint32_t i=ro;
    for (;;) {
        if (i>so || so-i<16) return 0;
        uint8_t z=0;
        for (unsigned j=0;j<16;++j) z|=b[i+j];
        if (!z) break;
        if (fn && !fn(ctx,AV_RESERVE,0,b+i,16)) return 0;
        i+=16;
    }
    unsigned depth=0, root=0;
    uint8_t children[32]={0};
    for (i=so; i<so+sl;) {
        uint32_t token=av_be32(b+i); i+=4;
        uint32_t remaining=so+sl-i;
        if (token==1) {
            const uint32_t n=terminator(b+i,remaining);
            const uint32_t padded=(n+4)&~3u;
            if (n==remaining || padded>remaining || !item_name(b+i,n,1) ||
                depth==32 || (depth ? n==0 : (root || n!=0))) return 0;
            if (depth) children[depth-1]=1;
            else root=1;
            children[depth++]=0;
            if (fn && !fn(ctx,AV_BEGIN,(const char *)b+i,0,0)) return 0;
            i+=padded;
        } else if (token==2) {
            if (!depth) return 0;
            --depth;
            if (fn && !fn(ctx,AV_END,0,0,0)) return 0;
        } else if (token==3) {
            if (!depth || children[depth-1] || remaining<8) return 0;
            const uint32_t n=av_be32(b+i), off=av_be32(b+i+4);
            i+=8;
            if (n>remaining-8 || off>=nl) return 0;
            const uint32_t padded=(n+3)&~3u;
            const uint32_t namelen=terminator(b+no+off,nl-off);
            if (padded>remaining-8 || namelen==nl-off || !item_name(b+no+off,namelen,0)) return 0;
            if (fn && !fn(ctx,AV_PROP,(const char *)b+no+off,b+i,n)) return 0;
            i+=padded;
        } else if (token==4) {
            continue;
        } else if (token==9) {
            return root && depth==0 && i==so+sl;
        } else return 0;
    }
    return 0;
}
