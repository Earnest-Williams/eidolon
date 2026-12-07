#include "backing_spans.h"

enum { BP_DESCRIPTOR=40, BP_MAX_MAP=128*1024 };
static uint64_t le(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static int range(const uint8_t *d,uint64_t *a,uint64_t *b) {
    *a=le(d+8,8);
    uint64_t pages=le(d+24,8);
    if((*a&(BP_PAGE-1)) || pages>(UINT64_MAX-*a)/BP_PAGE) return 0;
    *b=*a+pages*BP_PAGE;
    return 1;
}
static int select_spans(const eidolon_handoff *h,unsigned want,unsigned chunk,unsigned gap,
                        unsigned partial,bp_plan *out) {
    /* Everything above 16 MiB. The kernel reaches frames through the
       firmware's one-to-one tables, never through a sandbox's. */
    const uint64_t lower=UINT64_C(0x01000000), upper=UINT64_C(1)<<46;
    if(!h || !out || !want || (gap && !chunk) || !h->memory_map ||
       h->descriptor_version!=1 || h->descriptor_bytes<BP_DESCRIPTOR ||
       !h->map_bytes || h->map_bytes>BP_MAX_MAP || h->map_bytes%h->descriptor_bytes) return 0;
    const uint8_t *map=h->memory_map;
    size_t stride=h->descriptor_bytes,n=h->map_bytes/stride;
    bp_plan plan;
    plan.used=plan.pages=0;
    for(size_t i=0;i<n;i++) {
        uint64_t a,b;
        if(!range(map+i*stride,&a,&b)) return 0;
    }
    for(size_t i=0;i<n && plan.pages<want;i++) {
        const uint8_t *d=map+i*stride;
        uint64_t attr=le(d+32,8),a,b;
        if(le(d,4)!=7 || !(attr&8) || (attr>>63)) continue;
        if(!range(d,&a,&b)) return 0;
        if(a<lower) a=lower;
        if(b>upper) b=upper;
        if(b<=a) continue;
        /* Compare the eligible part against every other descriptor,
           including reserved types. Do not rely on firmware sort order. */
        for(size_t j=0;j<n;j++) if(j!=i) {
            uint64_t c,e;
            if(!range(map+j*stride,&c,&e) || (c<e && a<e && c<b)) return 0;
        }
        while(a<b && plan.pages<want) {
            unsigned take=(unsigned)((b-a)/BP_PAGE);
            if(chunk && take>chunk) take=chunk;
            if(take>want-plan.pages) take=want-plan.pages;
            if(plan.used==BP_SPANS) {
                if(!partial) return 0;
                want=plan.pages;
                break;
            }
            plan.span[plan.used++]=(bp_span){a,plan.pages,take};
            plan.pages+=take;
            a+=(uint64_t)take*BP_PAGE;
            uint64_t skip=(uint64_t)gap*BP_PAGE;
            if(skip>=b-a) break;
            a+=skip;
        }
    }
    if(partial?plan.pages<partial:plan.pages!=want) return 0;
    for(unsigned i=0;i<plan.used;i++) {
        out->span[i].base=plan.span[i].base;
        out->span[i].first=plan.span[i].first;
        out->span[i].count=plan.span[i].count;
    }
    out->used=plan.used;
    out->pages=plan.pages;
    return 1;
}
int bp_select(const eidolon_handoff *h,unsigned want,unsigned chunk,unsigned gap,bp_plan *out) {
    return select_spans(h,want,chunk,gap,0,out);
}
int bp_select_all(const eidolon_handoff *h,unsigned min,unsigned max,bp_plan *out) {
    return min && min<=max && select_spans(h,max,0,0,min,out);
}
static void renumber(bp_plan *p) {
    unsigned first=0,used=0;
    for(unsigned i=0;i<p->used;i++) {
        if(!p->span[i].count) continue;
        p->span[used]=p->span[i];
        p->span[used++].first=first;
        first+=p->span[i].count;
    }
    p->used=used;
    p->pages=first;
}
int bp_carve(bp_plan *p,unsigned pages,uint64_t *base) {
    if(!p || !base || !pages) return 0;
    for(unsigned i=p->used;i--;) {
        bp_span *s=&p->span[i];
        if(s->count<pages) continue;
        s->count-=pages;
        *base=s->base+(uint64_t)s->count*BP_PAGE;
        renumber(p);
        return 1;
    }
    return 0;
}
int bp_trim(bp_plan *p,unsigned pages) {
    if(!p || !pages || pages>p->pages) return 0;
    unsigned left=pages;
    for(unsigned i=0;i<p->used;i++) {
        if(p->span[i].count>left) p->span[i].count=left;
        left-=p->span[i].count;
    }
    renumber(p);
    return 1;
}
uint64_t bp_address(const bp_plan *p,unsigned i,unsigned *span) {
    if(i>=p->pages) return 0;
    unsigned lo=0,hi=p->used;
    while(lo+1<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(p->span[mid].first<=i) lo=mid;
        else hi=mid;
    }
    if(span) *span=lo;
    return p->span[lo].base+(uint64_t)(i-p->span[lo].first)*BP_PAGE;
}
int bp_index(const bp_plan *p,uint64_t phys,unsigned *i) {
    if(phys&(BP_PAGE-1)) return 0;
    for(unsigned j=0;j<p->used;j++) {
        const bp_span *s=&p->span[j];
        if(phys>=s->base && phys-s->base<(uint64_t)s->count*BP_PAGE) {
            *i=s->first+(unsigned)((phys-s->base)/BP_PAGE);
            return 1;
        }
    }
    return 0;
}
