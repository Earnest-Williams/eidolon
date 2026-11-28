/* Structural ELF validation. No fixture is executed. */
#include "../guest/runtime.h"
#include "../guest/guest_abi.h"
#include "../guest/byte_ops.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Alignas(4096) unsigned char stack[GU_RUNTIME_STACK];
static uint64_t pd[512], previous[512];
static gu_image_start image, old;

static uint64_t get(const unsigned char *p,unsigned n) {
    uint64_t value=0;
    for(unsigned i=0;i<n;i++) value|=(uint64_t)p[i]<<(i*8);
    return value;
}
static void put(unsigned char *p,unsigned n,uint64_t value) {
    for(unsigned i=0;i<n;i++) p[i]=(unsigned char)(value>>(i*8));
}
static void reject(const unsigned char *bytes,size_t n) {
    assert(!gu_rt_prepare(bytes,n,pd,0,stack,&image));
    assert(!memcmp(pd,previous,sizeof pd));
    assert(!memcmp(&image,&old,sizeof image));
}
static void field(unsigned char *work,const unsigned char *good,size_t n,size_t at,unsigned bytes,uint64_t value) {
    assert(at+bytes<=n);
    memcpy(work,good,n);
    put(work+at,bytes,value);
    reject(work,n);
}
static unsigned char *mapped(uint64_t v) {
    const uint64_t mask=UINT64_C(0x000ffffffffff000);
    uint64_t pde=pd[(v>>21)&511];
    assert(pde&1);
    const uint64_t *table=(const uint64_t *)(uintptr_t)(pde&mask);
    uint64_t pte=table[(v>>12)&511];
    assert(pte&1);
    return (unsigned char *)(uintptr_t)((pte&mask)|(v&4095));
}
static void byte_ops(void) {
    unsigned char source[96], out[96];
    for(unsigned i=0;i<sizeof(source);i++) source[i]=(unsigned char)(i+11);
    for(unsigned offset=0;offset<16;offset++) for(unsigned n=0;n<=63;n++) {
        memset(out,0xa5,sizeof(out));
        gu_copy_bytes(out+offset,source+offset,n);
        for(unsigned i=0;i<sizeof(out);i++)
            assert(out[i]==(i>=offset && i-offset<n?source[i]:0xa5));
        gu_zero_bytes(out+offset,n);
        for(unsigned i=0;i<sizeof(out);i++)
            assert(out[i]==(i>=offset && i-offset<n?0:0xa5));
    }
}
static void reload_slack(const unsigned char *elf,size_t n) {
    uint64_t ph=get(elf+32,8), count=get(elf+56,2);
    for(uint64_t at=ph;at<ph+56*count;at+=56) if(get(elf+at,4)==1) {
        uint64_t start=get(elf+at+16,8), mem=get(elf+at+40,8);
        for(uint64_t v=start&~UINT64_C(4095);v<start+mem;v+=4096) memset(mapped(v),0xa5,4096);
    }
    assert(gu_rt_prepare(elf,n,pd,0,stack,&image));
    for(uint64_t at=ph;at<ph+56*count;at+=56) if(get(elf+at,4)==1) {
        uint64_t base=get(elf+at+8,8),start=get(elf+at+16,8);
        uint64_t file=get(elf+at+32,8), mem=get(elf+at+40,8);
        for(uint64_t v=start&~UINT64_C(4095);v<((start+mem+4095)&~UINT64_C(4095));v++)
            assert(*mapped(v)==(v>=start && v-start<file?elf[base+v-start]:0));
    }
}
static void split_map(void) {
    const uint64_t left=GU_ANON_HIGH-4096,right=GU_ANON_HIGH;
    assert(gu_rt_pages(GU_VM_MAP,left-4096,4096) && gu_rt_pages(GU_VM_MAP,right+4096,4096));
    mapped(left-4096)[4095]=17; mapped(right+4096)[0]=29;
    for(unsigned repeat=0;repeat<2;repeat++) {
        assert(gu_rt_pages(GU_VM_MAP,left,8192));
        assert(gu_rt_span(left,8192,GU_PERM_WRITE) && !gu_rt_span(left,8192,GU_PERM_EXEC));
        for(unsigned i=0;i<4096;i++) {
            assert(!mapped(left)[i] && !mapped(right)[i]);
            mapped(left)[i]=0x5a; mapped(right)[i]=0xa5;
        }
        assert(mapped(left-4096)[4095]==17 && mapped(right+4096)[0]==29);
        assert(gu_rt_pages(GU_VM_UNMAP,left,8192) && !gu_rt_span(left,8192,0));
    }
}
int main(int argc,char **argv) {
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb");
    assert(f && fseek(f,0,SEEK_END)==0);
    long length=ftell(f);
    assert(length>0 && length<GU_RT_IMAGE_MAX && fseek(f,0,SEEK_SET)==0);
    size_t size=(size_t)length;
    unsigned char *good=malloc(size),*work=malloc(size);
    assert(good && work && fread(good,1,size,f)==size && fclose(f)==0);
    assert(gu_rt_prepare(good,size,pd,0,stack,&image));
    memcpy(previous,pd,sizeof pd);
    old=image;
    for(size_t n=0;n<64;n++) reject(good,n);
    reject(0,size);
    assert(!gu_rt_prepare(good,size,0,0,stack,&image));
    assert(!gu_rt_prepare(good,size,pd,0,0,&image));
    assert(!gu_rt_prepare(good,size,pd,0,stack,0));
    size_t ph=(size_t)get(good+32,8), count=(size_t)get(good+56,2), text=0,data=0,sp=0;
    for(size_t at=ph;at<ph+56*count;at+=56) {
        if(get(good+at,4)==1) {
            if(get(good+at+4,4)==5) text=at;
            if(get(good+at+4,4)==6) data=at;
        }
        if(get(good+at,4)==0x6474e551) sp=at;
    }
    assert(text && data && sp);
    field(work,good,size,32,8,0);
    field(work,good,size,32,8,ph+1);
    field(work,good,size,32,8,UINT64_MAX);
    field(work,good,size,52,2,63);
    field(work,good,size,54,2,55);
    field(work,good,size,56,2,33);
    field(work,good,size,sp+4,4,7);
    field(work,good,size,sp,4,7);
    field(work,good,size,sp,4,3);
    field(work,good,size,sp,4,0);
    field(work,good,size,text+4,4,7);
    field(work,good,size,text+32,8,UINT64_MAX);
    field(work,good,size,data+40,8,UINT64_MAX);
    field(work,good,size,data+16,8,get(good+text+16,8));
    field(work,good,size,24,8,get(good+data+16,8));
    field(work,good,size,24,8,get(good+text+16,8)+get(good+text+32,8));
    byte_ops();
    reload_slack(good,size);
    /* A valid unaligned data extent exercises leading slack as well. */
    memcpy(work,good,size);
    put(work+data+8,8,get(good+data+8,8)+1);
    put(work+data+16,8,get(good+data+16,8)+1);
    reload_slack(work,size);
    split_map();
    puts("Native memory: exact byte counts, file/data/slack reset and cross-arena remap with neighbor canaries PASS");
    free(work); free(good);
    puts("Native ELF validator: header/range/entry/stack validation and unchanged state on refusal PASS");
}
