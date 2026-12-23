/* Replay R4.2: the virtual CPU profile, as an execution contract.

   A profile is what cpuid answers a stored launch, together with the
   architectural state it promises (the ring-3 CR4 bits and XCR0). It has a
   format version, the version of the instruction policy it was made for,
   a canonical encoding and the SHA-256 of that encoding, its id. Kinds:

   - native-derived: built once per boot on the boot processor from the
     CPU's own answers through the masks below. The default.
   - recorded: decoded from a recording's header; a replay answers from it,
     once this machine is shown to satisfy it (vcpu_satisfiable).
   - portable (a defined baseline for use across machines) is reserved.

   Consistency with what Eidolon preserves: XSAVE and OSXSAVE are reported
   only when the machine contract enables OSXSAVE, the AVX family only when
   XCR0 enables both SSE and AVX state, and leaf 0xD reports exactly the
   XCR0 the contract applies, which is also the component set every
   context switch saves (guest_enter.S, XSAVE with that XCR0). Subleaf 1
   offers none of XSAVEOPT, XSAVEC, XGETBV1 or XSAVES: their results depend
   on hardware tracking of which state is in use.

   Canonical encoding (little-endian): "VCPU" format16 policy16 kind8
   xcr0_64 cr4_64 n16 { leaf32 subleaf32 eax32 ebx32 ecx32 edx32 }, leaves
   in ascending (leaf, subleaf) order. docs/native-replay.md, "The virtual
   profile as a contract". */
#ifdef EIDOLON_RT_DEMAND
#include "../src/hash.h"
enum { VCPU_FORMAT=1, VCPU_POLICY=1, VCPU_LEAVES_MAX=8, VCPU_ENTRY=24, VCPU_HEAD=27,
       VCPU_BYTES_MAX=VCPU_HEAD+VCPU_LEAVES_MAX*VCPU_ENTRY };
enum { VCPU_NATIVE_DERIVED=1, VCPU_RECORDED=2, VCPU_PORTABLE=3 };
enum { VCPU_LEAF1_ECX=(1u<<0)|(1u<<1)|(1u<<9)|(1u<<12)|(1u<<13)|(1u<<19)|(1u<<20)|(1u<<22)|
                      (1u<<23)|(1u<<25)|(1u<<26)|(1u<<27)|(1u<<28)|(1u<<29),
       VCPU_LEAF1_EDX=(1u<<0)|(1u<<4)|(1u<<8)|(1u<<15)|(1u<<19)|(1u<<23)|(1u<<24)|(1u<<25)|(1u<<26),
       VCPU_LEAF7_EBX=(1u<<3)|(1u<<5)|(1u<<8)|(1u<<9)|(1u<<19)|(1u<<29),
       VCPU_EXT1_ECX=(1u<<0)|(1u<<5), VCPU_EXT1_EDX=(1u<<20)|(1u<<29),
       /* Features whose state lives in the AVX component of XCR0. */
       VCPU_AVX_ECX=(1u<<12)|(1u<<28)|(1u<<29), VCPU_AVX7_EBX=(1u<<5),
       VCPU_XSAVE_ECX=(1u<<26)|(1u<<27) };
typedef struct { uint32_t leaf, sub, r[4]; } vcpu_leaf;
typedef struct vcpu_profile {
    unsigned kind, format, policy, n;
    uint64_t xcr0, cr4;
    vcpu_leaf leaves[VCPU_LEAVES_MAX];
    uint8_t digest[32];
} vcpu_profile;
static vcpu_profile vcpu_native;

static void vcpu_put(uint8_t *p,uint64_t v,unsigned n) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(v>>(8*i));
}
static uint64_t vcpu_get(const uint8_t *p,unsigned n) {
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static __attribute__((unused)) unsigned vcpu_encode(const vcpu_profile *p,uint8_t out[VCPU_BYTES_MAX]) {
    out[0]='V'; out[1]='C'; out[2]='P'; out[3]='U';
    vcpu_put(out+4,p->format,2); vcpu_put(out+6,p->policy,2); vcpu_put(out+8,p->kind,1);
    vcpu_put(out+9,p->xcr0,8); vcpu_put(out+17,p->cr4,8); vcpu_put(out+25,p->n,2);
    for(unsigned i=0;i<p->n;i++) {
        uint8_t *e=out+VCPU_HEAD+i*VCPU_ENTRY;
        vcpu_put(e,p->leaves[i].leaf,4); vcpu_put(e+4,p->leaves[i].sub,4);
        for(unsigned k=0;k<4;k++) vcpu_put(e+8+4*k,p->leaves[i].r[k],4);
    }
    return VCPU_HEAD+p->n*VCPU_ENTRY;
}
/* The id covers everything but the kind, so a recorded profile keeps the
   id of the native-derived one it was taken from. */
static void vcpu_seal(vcpu_profile *p) {
    uint8_t bytes_out[VCPU_BYTES_MAX];
    const unsigned n=vcpu_encode(p,bytes_out);
    bytes_out[8]=0;
    tw_sha h;
    tw_sha_begin(&h);
    tw_sha_update(&h,bytes_out,n);
    tw_sha_end(&h,p->digest);
}
static __attribute__((unused)) int vcpu_decode(const uint8_t *in,unsigned n,vcpu_profile *out) {
    clear(out,sizeof(*out));
    if(n<VCPU_HEAD || in[0]!='V' || in[1]!='C' || in[2]!='P' || in[3]!='U') return 0;
    out->format=(unsigned)vcpu_get(in+4,2); out->policy=(unsigned)vcpu_get(in+6,2);
    out->xcr0=vcpu_get(in+9,8); out->cr4=vcpu_get(in+17,8); out->n=(unsigned)vcpu_get(in+25,2);
    if(out->format!=VCPU_FORMAT || out->n>VCPU_LEAVES_MAX || n!=VCPU_HEAD+out->n*VCPU_ENTRY) return 0;
    for(unsigned i=0;i<out->n;i++) {
        const uint8_t *e=in+VCPU_HEAD+i*VCPU_ENTRY;
        out->leaves[i].leaf=(uint32_t)vcpu_get(e,4); out->leaves[i].sub=(uint32_t)vcpu_get(e+4,4);
        for(unsigned k=0;k<4;k++) out->leaves[i].r[k]=(uint32_t)vcpu_get(e+8+4*k,4);
        if(i && (out->leaves[i].leaf<out->leaves[i-1].leaf ||
                 (out->leaves[i].leaf==out->leaves[i-1].leaf && out->leaves[i].sub<=out->leaves[i-1].sub)))
            return 0;
    }
    out->kind=VCPU_RECORDED;
    vcpu_seal(out);
    return 1;
}
static void vcpu_add(vcpu_profile *p,uint32_t leaf,uint32_t sub,uint32_t a,uint32_t b,uint32_t c,uint32_t d) {
    if(p->n==VCPU_LEAVES_MAX) eidolon_park();
    p->leaves[p->n++]=(vcpu_leaf){leaf,sub,{a,b,c,d}};
}
/* On the boot processor, after the machine contract is applied. */
static void vcpu_build_native(void) {
    vcpu_profile *p=&vcpu_native;
    clear(p,sizeof(*p));
    p->kind=VCPU_NATIVE_DERIVED; p->format=VCPU_FORMAT; p->policy=VCPU_POLICY;
    p->xcr0=machine_target.xcr0; p->cr4=machine_target.cr4;
    const int xsave=(machine_target.cr4&CR4_OSXSAVE)!=0, avx=(machine_target.xcr0&6)==6;
    const unsigned top=features(0,0,0);
    const unsigned served=xsave && top>=0xd?0xd:top>=7?7:1;
    vcpu_add(p,0,0,served,features(0,0,1),features(0,0,2),features(0,0,3));
    uint32_t ecx=features(1,0,2)&VCPU_LEAF1_ECX;
    if(!xsave) ecx&=~(uint32_t)VCPU_XSAVE_ECX;
    if(!avx) ecx&=~(uint32_t)VCPU_AVX_ECX;
    vcpu_add(p,1,0,features(1,0,0),(features(1,0,1)&0xff00u)|(1u<<16),ecx,features(1,0,3)&VCPU_LEAF1_EDX);
    if(top>=7) {
        uint32_t ebx=features(7,0,1)&VCPU_LEAF7_EBX;
        if(!avx) ebx&=~(uint32_t)VCPU_AVX7_EBX;
        vcpu_add(p,7,0,0,ebx,0,0);
    }
    if(served>=0xd) {
        const uint32_t size=features(0xd,0,1); /* for the XCR0 now enabled */
        vcpu_add(p,0xd,0,(uint32_t)machine_target.xcr0,size,size,(uint32_t)(machine_target.xcr0>>32));
        if(avx) vcpu_add(p,0xd,2,features(0xd,2,0),features(0xd,2,1),0,0);
    }
    const unsigned ext=features(0x80000000,0,0);
    vcpu_add(p,0x80000000u,0,ext>=0x80000001u?0x80000001u:0x80000000u,0,0,0);
    if(ext>=0x80000001u)
        vcpu_add(p,0x80000001u,0,0,0,features(0x80000001,0,2)&VCPU_EXT1_ECX,
                 features(0x80000001,0,3)&VCPU_EXT1_EDX);
    vcpu_seal(p);
    serial_write("EIDOLON_VCPU_PROFILE kind=native-derived format="); serial_hex_width(p->format,2);
    serial_write(" policy="); serial_hex_width(p->policy,2);
    serial_write(" leaves="); serial_hex_width(p->n,2);
    serial_write(" id=");
    for(unsigned i=0;i<16;i++) serial_hex_width(p->digest[i],2);
    serial_write("\n");
    /* R4.4: the CPU's own answers for the leaves the gate compares, since
       no program can read them any more (every start is mediated). */
    static const uint32_t shown[]={0,1,7,0xd,0x80000000u,0x80000001u,0x40000000u,0xb};
    for(unsigned i=0;i<sizeof(shown)/sizeof(shown[0]);i++) {
        serial_write("EIDOLON_VCPU_NATIVE "); serial_hex_width(shown[i],8);
        for(unsigned k=0;k<4;k++) { serial_write(" "); serial_hex_width(features(shown[i],0,k),8); }
        serial_write("\n");
    }
}
/* Leaves 7 and 0xD are indexed by subleaf; the others ignore ECX. Every
   leaf and subleaf the profile does not list reads as zeros. */
static void vcpu_answer(const vcpu_profile *p,uint32_t leaf,uint32_t sub,uint32_t out[4]) {
    out[0]=out[1]=out[2]=out[3]=0;
    const int indexed=leaf==7 || leaf==0xd;
    for(unsigned i=0;i<p->n;i++)
        if(p->leaves[i].leaf==leaf && (!indexed || p->leaves[i].sub==sub)) {
            for(unsigned k=0;k<4;k++) out[k]=p->leaves[i].r[k];
            return;
        }
}
/* Whether this machine can honour a recorded profile: the same format,
   policy and architectural state; every feature bit the recording offered
   is offered here; every other value is the same. 0 refuses. */
static int vcpu_feature(uint32_t leaf,uint32_t sub,unsigned reg) {
    return (leaf==1 && (reg==2 || reg==3)) || (leaf==7 && sub==0 && reg==1) ||
           (leaf==0x80000001u && (reg==2 || reg==3));
}
static __attribute__((unused)) int vcpu_satisfiable(const vcpu_profile *recorded,const vcpu_profile *now) {
    if(recorded->format!=now->format || recorded->policy!=now->policy ||
       recorded->xcr0!=now->xcr0 || recorded->cr4!=now->cr4) return 0;
    for(unsigned i=0;i<recorded->n;i++) {
        const vcpu_leaf *r=&recorded->leaves[i];
        uint32_t here[4];
        vcpu_answer(now,r->leaf,r->sub,here);
        for(unsigned k=0;k<4;k++) {
            if(vcpu_feature(r->leaf,r->sub,k)) { if(r->r[k]&~here[k]) return 0; }
            else if(r->r[k]!=here[k]) return 0;
        }
    }
    return 1;
}
/* The profile a sandbox is answered from. */
static __attribute__((unused)) const vcpu_profile *vcpu_of(const gu_sandbox *s) {
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(s->launch.profile) return s->launch.profile;
#endif
    (void)s;
    return &vcpu_native;
}
static __attribute__((unused)) void vcpu_id_write(const vcpu_profile *p) {
    for(unsigned i=0;i<16;i++) serial_hex_width(p->digest[i],2);
}
#endif
