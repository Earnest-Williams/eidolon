#include "build_handoff.h"
#include "native_user.h"

static uint8_t input[J5_VECTOR_SIZE], result[J5_RESULT_SIZE];
#if J5_MODE == 4
__attribute__((used)) static const uint8_t large_rodata[300*1024]={0x5a};
#endif

_Noreturn void en_entry(uint64_t record) {
    gu_startup start;
    uint64_t read, write;
    if(!en_startup(record,&start) || start.ncaps!=2 ||
       !en_cap(&start,GU_CAP_FILE_READ,&read) || !en_cap(&start,GU_CAP_FILE_WRITE,&write))
        en_exit(71);
    if(en_write("no console\n",11) || en_call(GU_HANDOFF_SEAL,write,0,0) ||
       en_call(GU_PUBLISH,0,0,0))
        en_exit(72);
#if J5_MODE == 2
    en_exit(0);
#endif
    size_t n=0;
#if J5_MODE == 4
    if(!en_cap_read(read,sizeof(input)+1,input,1,&n) || n) en_exit(73);
#endif
    if(!en_cap_read(read,0,input,sizeof(input),&n) || n!=sizeof(input) ||
       !en_cap_close(read) || en_cap_read(read,0,input,1,&n)) en_exit(73);
    for(unsigned i=0;i<J5_VECTOR_HEAD;i++) if(input[i]!=(uint8_t)"EIDXOR01"[i]) en_exit(74);
    for(unsigned k=0;k<J5_VECTOR_CASES;k++) {
        _Alignas(16) uint8_t a_space[J5_RESULT_STRIDE+8];
        _Alignas(16) uint8_t b_space[J5_RESULT_STRIDE+8];
        _Alignas(16) uint8_t d_space[J5_RESULT_STRIDE+8];
        const unsigned a_off=k<9?k:k==9?1:0;
        const unsigned b_off=k<9?k:k==10?5:0;
        const unsigned d_off=k<9?k:0;
        uint8_t *const a=a_space+J5_CANARY+a_off;
        uint8_t *const b=b_space+J5_CANARY+b_off;
        uint8_t *const d=k==9?a:k==10?b:d_space+J5_CANARY+d_off;
        for(unsigned i=0;i<J5_RESULT_STRIDE+8;i++) a_space[i]=b_space[i]=d_space[i]=0xa5;
        for(unsigned i=0;i<J5_OPERAND;i++) {
            a[i]=input[J5_VECTOR_HEAD+k*2*J5_OPERAND+i];
            b[i]=input[J5_VECTOR_HEAD+k*2*J5_OPERAND+J5_OPERAND+i];
        }
        for(unsigned i=0;i<J5_OPERAND;i++) {
#if J5_MODE == 1
            d[i]=a[i]|b[i];
#else
            d[i]=a[i]^b[i];
#endif
        }
#if J5_MODE == 3
        d[-1]=0;
#endif
        for(unsigned i=0;i<J5_RESULT_STRIDE;i++)
            result[k*J5_RESULT_STRIDE+i]=(d-J5_CANARY)[i];
    }
    if(en_cap_write(write+1,0,result,sizeof(result),0) ||
       en_cap_write(write,1,result,sizeof(result),1) ||
       !en_cap_write(write,0,result,sizeof(result),0) ||
       en_cap_write(write,0,result,sizeof(result),0))
        en_exit(75);
    en_exit(J5_MODE==5?1:0);
}
