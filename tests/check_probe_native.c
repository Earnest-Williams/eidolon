#include <assert.h>
#include <setjmp.h>
#include <stdio.h>

/* Compile the actual native screen/driver code with only port access and HLT
 * replaced. This isn't a firmware, assembly handoff, or timing test. */
#define EIDOLON_PROBE_HOST_IO
#include <stdint.h>
static uint8_t x86_in8(uint16_t);
static void x86_out8(uint16_t,uint8_t);
static _Noreturn void probe_host_park(void);
#include "../src/uefi_native.c"

enum { W=320,H=160 };
static uint32_t pixels[W*H];
static jmp_buf stop;
static unsigned io_reads, io_writes, pos, phase, mode;
static const struct {uint8_t status, data;} replies[]={
    {0x41,0x19}, /* input parity error: discard spurious P */
    {0x21,0x1e}, /* mouse report: discard spurious A */
    {1,0x19},{1,0x1e},{1,0x13},{1,0x25},{1,0x1c}
};

static uint8_t x86_in8(uint16_t port) {
    assert(++io_reads<12000);
    if (port==0x64) {
        if (mode==3) return 2; /* permanently busy */
        if (!phase) return 0;
        if (phase==1) return 1;
        assert(pos<sizeof replies/sizeof replies[0]);
        return replies[pos].status;
    }
    assert(port==0x60 && phase);
    if (phase==1) { phase=2; return mode==2 ? 4 : 0x47; }
    assert(pos<sizeof replies/sizeof replies[0]);
    return replies[pos++].data;
}
static void x86_out8(uint16_t port,uint8_t data) {
    assert(port==0x64 && data==0x20 && !phase);
    ++io_writes; phase=1;
}
static _Noreturn void probe_host_park(void) { longjmp(stop,1); }

static void run(unsigned which) {
    mode=which;
    io_reads=io_writes=phase=pos=0;
    const probe_native_state state={pixels,W,H,W,which!=2,2,which!=0};
    if (!setjmp(stop)) probe_native_main(&state);
    assert(pixels[0]==0x151515 && pixels[16*W+22]==0xbcbcbc);
    /* Different first glyph (P vs N) after successful PARK or no input. */
    assert(pixels[132*W+18]==(which==1 ? 0xf4f4f4 : 0x151515));
    if (which==0) assert(!io_reads && !io_writes);
    if (which==1) assert(io_writes==1 && pos==sizeof replies/sizeof replies[0]);
    if (which==2) assert(io_writes==1 && !pos);
    if (which==3) assert(io_reads==10000 && !io_writes);
}
int main(void) {
    for (unsigned i=0;i<=3;++i) run(i);
    puts("PASS: native framebuffer shell and controller gate with modeled I/O");
}
