/* Replay R4.2: the virtual CPU profile's encoding, id and satisfiability
   rule (guest/kernel_vcpu_profile.inc), on the host, against made-up CPUs. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EIDOLON_RT_DEMAND 1
enum { CR4_OSXSAVE=1u<<18 };
typedef struct { uint64_t cr0, cr4, xcr0, efer; } machine_view;
static machine_view machine_target;
typedef struct { int unused; } gu_sandbox;
static unsigned cpu[0x20][4], ext[2][4], leaf7[4], leafd[3][4];
static unsigned features(unsigned leaf,unsigned sub,unsigned reg) {
    if(leaf>=0x80000000u) return leaf-0x80000000u<2?ext[leaf-0x80000000u][reg]:0;
    if(leaf==7) return sub?0:leaf7[reg];
    if(leaf==0xd) return sub<3?leafd[sub][reg]:0;
    return leaf<0x20?cpu[leaf][reg]:0;
}
static void clear(void *p,size_t n) { memset(p,0,n); }
static void eidolon_park(void) { fprintf(stderr,"park\n"); exit(2); }
static char line[512];
static void serial_write(const char *s) { strncat(line,s,sizeof(line)-strlen(line)-1); }
void serial_hex_width(uint64_t v,unsigned width) {
    char t[17]; snprintf(t,sizeof(t),"%0*llx",(int)width,(unsigned long long)v); serial_write(t);
}
#include "../guest/kernel_vcpu_profile.inc"

static int failures;
static void expect(int ok,const char *what) {
    if(!ok) { fprintf(stderr,"FAIL: %s\n",what); ++failures; }
}
/* A Haswell-like CPU: AVX, AVX2, XSAVE, rdrand, an APIC ID, the hypervisor bit. */
static void haswell(void) {
    memset(cpu,0,sizeof(cpu)); memset(ext,0,sizeof(ext)); memset(leaf7,0,sizeof(leaf7)); memset(leafd,0,sizeof(leafd));
    cpu[0][0]=0xd; cpu[0][1]=0x756e6547; cpu[0][2]=0x6c65746e; cpu[0][3]=0x49656e69;
    cpu[1][0]=0x306c3; cpu[1][1]=0x03100800; cpu[1][2]=0xfed83203u|(1u<<30)|(1u<<31); cpu[1][3]=0x178bfbfd;
    leaf7[1]=0x000027ab|(1u<<11)|(1u<<18);
    leafd[0][0]=7; leafd[0][1]=0x340; leafd[0][2]=0x340; leafd[1][0]=1; leafd[2][0]=256; leafd[2][1]=576;
    ext[0][0]=0x80000008u; ext[1][2]=0x21; ext[1][3]=0x2c100800;
    machine_target=(machine_view){0x22,(1u<<2)|(1u<<9)|(1u<<10)|CR4_OSXSAVE,7,0x800};
}
int main(void) {
    haswell();
    vcpu_build_native();
    expect(strstr(line,"EIDOLON_VCPU_PROFILE kind=native-derived format=01 policy=01 leaves=07 id=")!=0,line);
    uint32_t r[4];
    vcpu_answer(&vcpu_native,1,0,r);
    expect(r[1]==0x00010800 && !(r[2]&(1u<<30)) && !(r[2]&(1u<<31)) && (r[2]&(1u<<28)),"leaf 1 masks");
    vcpu_answer(&vcpu_native,7,0,r);
    expect(!(r[1]&(1u<<11)) && !(r[1]&(1u<<18)) && (r[1]&(1u<<5)),"leaf 7 masks");
    vcpu_answer(&vcpu_native,7,1,r);
    expect(!r[0] && !r[1] && !r[2] && !r[3],"leaf 7 subleaf 1 is zeros");
    vcpu_answer(&vcpu_native,0xd,0,r);
    expect(r[0]==7 && r[1]==0x340 && r[2]==0x340 && r[3]==0,"leaf 0xd reports the contract XCR0");
    vcpu_answer(&vcpu_native,0xd,1,r);
    expect(!r[0],"no XSAVEOPT, XSAVEC, XGETBV1 or XSAVES");
    vcpu_answer(&vcpu_native,0xb,0,r);
    expect(!r[0] && !r[1] && !r[2] && !r[3],"topology leaf is zeros");

    /* Encode, decode: the same answers and the same id; kind is recorded. */
    uint8_t enc[VCPU_BYTES_MAX];
    const unsigned n=vcpu_encode(&vcpu_native,enc);
    vcpu_profile rec;
    expect(vcpu_decode(enc,n,&rec),"decode");
    expect(rec.kind==VCPU_RECORDED && !memcmp(rec.digest,vcpu_native.digest,32),"id survives the kind");
    expect(vcpu_satisfiable(&rec,&vcpu_native),"a profile satisfies itself");
    enc[5]^=1;
    expect(!vcpu_decode(enc,n,&rec),"a foreign format is refused");
    enc[5]^=1;
    expect(!vcpu_decode(enc,n-1,&rec),"a short encoding is refused");

    /* A recorded feature this machine lacks: unsatisfiable. */
    vcpu_profile more=vcpu_native;
    more.leaves[1].r[2]|=1u<<1; /* already set on this CPU: still fine */
    expect(vcpu_satisfiable(&more,&vcpu_native),"a feature present here");
    vcpu_profile fewer=vcpu_native;
    fewer.leaves[1].r[2]&=~(1u<<23); /* recorded without POPCNT */
    expect(vcpu_satisfiable(&fewer,&vcpu_native),"a recording that offered less");
    cpu[1][2]&=~(1u<<23); /* this machine lacks POPCNT */
    vcpu_profile recorded=vcpu_native;
    line[0]=0; vcpu_build_native();
    expect(!vcpu_satisfiable(&recorded,&vcpu_native),"a recorded feature missing here");
    expect(memcmp(recorded.digest,vcpu_native.digest,32)!=0,"a different CPU, a different id");
    haswell(); line[0]=0; vcpu_build_native();
    vcpu_profile sig=vcpu_native;
    sig.leaves[1].r[0]^=1;
    expect(!vcpu_satisfiable(&sig,&vcpu_native),"another signature");
    vcpu_profile state=vcpu_native;
    state.xcr0=3;
    expect(!vcpu_satisfiable(&state,&vcpu_native),"another XCR0");

    /* Without AVX state enabled the AVX family and leaf 0xD subleaf 2 go. */
    machine_target.xcr0=3; line[0]=0; vcpu_build_native();
    vcpu_answer(&vcpu_native,1,0,r);
    expect(!(r[2]&((1u<<12)|(1u<<28)|(1u<<29))) && (r[2]&(1u<<27)),"no AVX family without AVX state");
    vcpu_answer(&vcpu_native,7,0,r);
    expect(!(r[1]&(1u<<5)),"no AVX2 without AVX state");
    vcpu_answer(&vcpu_native,0xd,2,r);
    expect(!r[0],"no AVX component without AVX state");
    /* Without OSXSAVE no XSAVE at all, and no leaf 0xD. */
    machine_target.cr4&=~(uint64_t)CR4_OSXSAVE; machine_target.xcr0=0; line[0]=0; vcpu_build_native();
    vcpu_answer(&vcpu_native,1,0,r);
    expect(!(r[2]&((1u<<26)|(1u<<27))),"no XSAVE without OSXSAVE");
    vcpu_answer(&vcpu_native,0,0,r);
    expect(r[0]==7,"leaf 7 is the highest served without XSAVE");
    vcpu_answer(&vcpu_native,0xd,0,r);
    expect(!r[0] && !r[1],"no leaf 0xd without XSAVE");
    if(failures) return 1;
    puts("R4.2 profile: masks, XCR0 consistency, encoding, id and satisfiability PASS");
    return 0;
}
