#include "native_user.h"

_Noreturn void en_entry(uint64_t record) {
    gu_startup startup;
    uint64_t input;
    size_t n;
    char data[16];
    if(!en_startup(record,&startup) || startup.argc!=1 || startup.ncaps!=2 ||
       !en_cap(&startup,GU_CAP_FILE_READ,&input) ||
       !en_cap_read(input,0,data,sizeof(data),&n))
        en_exit(81);
#if CASE_MODE == 4
    en_exit(n?81:0);
#else
    size_t after;
    if(!n || n>=sizeof(data) || !en_cap_read(input,n,data+n,sizeof(data)-n,&after) || after)
        en_exit(81);
    if(!en_write("first ",6) || !en_write(data,n) || !en_write(" last",5))
        en_exit(82);
#if CASE_MODE == 0
    en_exit(42);
#elif CASE_MODE == 1
    __asm__ volatile("ud2");
    en_exit(83);
#elif CASE_MODE == 2
    for(;;) __asm__ volatile("pause");
#elif CASE_MODE == 3
    if(startup.memory_bytes!=EN_PAGE || !en_map(GU_ANON_LOW,EN_PAGE))
        en_exit(84);
    (void)en_call(GU_VM_MAP_REQUIRED,GU_ANON_LOW+EN_PAGE,EN_PAGE,0);
    en_exit(85);
#else
#error unknown case mode
#endif
#endif
}
