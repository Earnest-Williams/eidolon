#include "../guest/runtime.h"
#include "../guest/guest_abi.h"
#include "../guest/byte_ops.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { ELF_HEADER=64, ELF_PHENT=56, FILE_BYTES=3*4096,
       TEXT=UINT64_C(0x60000000), DATA=UINT64_C(0x60100000) };
static _Alignas(4096) unsigned char stack[GU_RUNTIME_STACK];
static _Alignas(4096) unsigned char fixture[FILE_BYTES];
static uint64_t pd[512], previous[512];
static gu_image_start image;

static void put(unsigned char *p,unsigned n,uint64_t v) {
    for(unsigned i=0;i<n;i++) p[i]=(unsigned char)(v>>(8*i));
}
static void segment(unsigned char *at,unsigned type,unsigned flags,uint64_t offset,
                    uint64_t address,uint64_t file,uint64_t memory) {
    put(at,4,type); put(at+4,4,flags); put(at+8,8,offset);
    put(at+16,8,address); put(at+24,8,address); put(at+32,8,file);
    put(at+40,8,memory); put(at+48,8,4096);
}
static size_t build_fixture(unsigned char *p) {
    memset(p,0,FILE_BYTES);
    for(unsigned i=0;i<4096;i++) p[i]=(unsigned char)(0x40u+i);
    for(unsigned i=0;i<512;i++) p[4096+i]=(unsigned char)(0x80u+i);
    memset(p,0,ELF_HEADER);
    put(p,8,UINT64_C(0x00010102464c457f));
    put(p+16,2,2); put(p+18,2,62); put(p+20,4,1);
    put(p+24,8,TEXT+0x40);
    put(p+32,8,ELF_HEADER); put(p+52,2,ELF_HEADER); put(p+54,2,ELF_PHENT);
    put(p+56,2,3);
    segment(p+64,1,5,0,TEXT,4096,4096);
    segment(p+64+ELF_PHENT,1,6,4096,DATA,512,0x1800);
    segment(p+64+2*ELF_PHENT,0x6474e551,6,0,0,0,0);
    return FILE_BYTES;
}

typedef struct {
    const unsigned char *data;
    size_t size;
    unsigned reads, fail_at;
} source;
static int source_read(void *ctx,uint64_t offset,void *out,size_t n) {
    source *s=ctx;
    if(++s->reads==s->fail_at) return 0;
    assert(offset<=s->size && n<=s->size-offset);
    gu_copy_bytes(out,s->data+offset,n);
    return 1;
}
static unsigned char *mapped(uint64_t v) {
    const uint64_t mask=UINT64_C(0x000ffffffffff000);
    const uint64_t pde=pd[(v>>21)&511];
    assert(pde&1);
    const uint64_t *table=(const uint64_t *)(uintptr_t)(pde&mask);
    const uint64_t pte=table[(v>>12)&511];
    assert(pte&1);
    return (unsigned char *)(uintptr_t)((pte&mask)|(v&4095));
}
static void pages_of(unsigned char *out,uint64_t from,uint64_t to) {
    for(uint64_t v=from;v<to;v+=4096) gu_copy_bytes(out+(v-from),mapped(v),4096);
}
static void load_paths(void) {
    const size_t n=build_fixture(fixture);
    for(unsigned i=0;i<512;i++) pd[i]=i+31;
    for(size_t i=0;i<sizeof stack;i++) stack[i]=0xa5;
    assert(gu_rt_prepare(fixture,n,pd,0,stack,&image));
    unsigned char reference[3*4096];
    pages_of(reference,TEXT,TEXT+4096);
    pages_of(reference+4096,DATA,DATA+0x2000);
    assert(reference[0]==0x7f && reference[4096]==0x80);
    for(unsigned i=512;i<4096;i++) assert(reference[4096+i]==0);
    for(unsigned i=0;i<4096;i++) assert(reference[8192+i]==0);
    memset(fixture+4096+512,0xa5,4096-512);
    source s={fixture,n,0,0};
    assert(gu_rt_prepare_read(source_read,&s,n,pd,0,stack,&image)==GU_PREPARE_OK);
    unsigned char pinned[3*4096];
    pages_of(pinned,TEXT,TEXT+4096);
    pages_of(pinned+4096,DATA,DATA+0x2000);
    assert(!memcmp(reference,pinned,sizeof reference));
    assert(image.entry==TEXT+0x40 && image.phdr==TEXT+0x40);
    assert(s.reads==4);
    for(unsigned fail=1;fail<=s.reads;fail++) {
        memcpy(previous,pd,sizeof pd);
        source bad={fixture,n,0,fail};
        assert(gu_rt_prepare_read(source_read,&bad,n,pd,0,stack,&image)!=GU_PREPARE_OK);
        assert(bad.reads==fail && !memcmp(pd,previous,sizeof pd));
    }
    assert(gu_rt_prepare_read(0,0,n,pd,0,stack,&image)!=GU_PREPARE_OK);
    assert(gu_rt_prepare_read(source_read,&s,GU_RT_STATIC_ELF_FILE_MAX+1u,pd,0,stack,&image)
           !=GU_PREPARE_OK);
    assert(!memcmp(pd,previous,sizeof pd));
    gu_static_elf_info info;
    assert(gu_rt_inspect_static(fixture,n,&info));
    /* The data segment's second page holds no file bytes: it is a static. */
    assert(info.entry==TEXT+0x40 && info.load_segments==2 && info.mapped_pages==2 && info.static_pages==1);
    assert(!gu_rt_inspect_static(fixture,ELF_HEADER+2*ELF_PHENT,&info));
    fixture[8]=1;
    assert(!gu_rt_inspect_static(fixture,n,&info));
    fixture[8]=0;
    assert(gu_rt_inspect_static(fixture,n,&info));
}
static void startup_path(void) {
    const size_t n=build_fixture(fixture);
    source s={fixture,n,0,0};
    assert(gu_rt_prepare_read(source_read,&s,n,pd,0,stack,&image)==GU_PREPARE_OK);
    const char *args[]={"work/bin/launch.elf","alpha","",0};
    const gu_cap caps[]={{GU_CAP_CONSOLE,0},{GU_CAP_FILE_READ,1}};
    gu_startup_spec spec={args,3,500,GU_LAUNCH_MEMORY_DEFAULT,caps,2};
    const uint64_t record=gu_rt_startup(&spec,&image);
    assert(record>=GU_STACK && record+sizeof(gu_startup)<=image.stack_top);
    assert(record%16==8);
    gu_startup got;
    gu_copy_bytes(&got,(const uint8_t *)(uintptr_t)(stack+(record-GU_STACK)),sizeof got);
    assert(got.version==GU_LAUNCH_VERSION && got.argc==3 && got.ncaps==2);
    assert(got.time_ms==500 && got.memory_bytes==GU_LAUNCH_MEMORY_DEFAULT);
    assert(got.argv==record+sizeof(gu_startup)+2*sizeof(gu_cap));
    assert(got.caps==record+sizeof(gu_startup));
    gu_cap copied[2];
    gu_copy_bytes(copied,(const uint8_t *)(uintptr_t)(stack+(got.caps-GU_STACK)),sizeof copied);
    assert(copied[0].kind==GU_CAP_CONSOLE && copied[0].handle==0);
    assert(copied[1].kind==GU_CAP_FILE_READ && copied[1].handle==1);
    const uint64_t *argv=(const uint64_t *)(uintptr_t)(stack+(got.argv-GU_STACK));
    for(unsigned i=0;i<3;i++) {
        assert(argv[i]>=GU_STACK && argv[i]<image.stack_top);
        assert(!strcmp((const char *)(uintptr_t)(stack+(argv[i]-GU_STACK)),args[i]));
    }
    assert(argv[3]==0);
    const char *many[GU_ARG_COUNT_MAX+1]={"a","b","c","d","e","f","g","h","i"};
    gu_startup_spec too_many={many,GU_ARG_COUNT_MAX+1,1,1,0,0};
    assert(!gu_rt_startup(&too_many,&image));
    char long_arg[GU_ARG_BYTES_MAX+2];
    memset(long_arg,'x',sizeof long_arg-1);
    long_arg[sizeof long_arg-1]=0;
    const char *wide[]={"launch.elf",long_arg};
    gu_startup_spec too_long={wide,2,1,1,0,0};
    assert(!gu_rt_startup(&too_long,&image));
    char full[GU_ARG_TOTAL_MAX+8];
    memset(full,'y',sizeof full-1);
    full[sizeof full-1]=0;
    const char *totals[]={"launch.elf",full};
    gu_startup_spec too_much={totals,2,1,1,0,0};
    assert(!gu_rt_startup(&too_much,&image));
    gu_startup_spec no_start={args,3,1,1,0,0};
    assert(!gu_rt_startup(&no_start,0));
    assert(!gu_rt_startup(0,&image));
    assert(image.stack_top==GU_STACK+GU_RUNTIME_STACK);
}
int main(void) {
    load_paths();
    startup_path();
    puts("Native launch loader: pinned-file frames equal the span load, and a refusal changes no table PASS");
    puts("Native launch contract: arguments, budgets and capability handles copied into the program stack PASS");
    return 0;
}
