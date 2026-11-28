/* Differential C23 conversion tests against the development host's libc. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

extern long __isoc23_strtol(const char *,char **,int);
extern unsigned long __isoc23_strtoul(const char *,char **,int);
extern unsigned long long __isoc23_strtoull(const char *,char **,int);
extern long eid_test_strtol(const char *,char **,int);
extern unsigned long eid_test_strtoul(const char *,char **,int);
extern unsigned long long eid_test_strtoull(const char *,char **,int);

#define compare(fn,type) do { \
    char *native_end=(char *)text, *host_end=(char *)text; \
    errno=EDOM; \
    type native_result=eid_test_##fn(text,&native_end,base); \
    int native_errno=errno; \
    errno=EDOM; \
    type host_result=__isoc23_##fn(text,&host_end,base); \
    assert(native_result==host_result && native_end==host_end && errno==native_errno); \
} while(0)

static void check(const char *text,int base) {
    compare(strtol,long);
    compare(strtoul,unsigned long);
    compare(strtoull,unsigned long long);
}

int main(void) {
    unsigned total=0;
    const char *prefixes[]={"0b","-0b","\t+0B","  -0B"};
    const char *tails[]={"","x","\t"};
    const int bases[]={0,2,8,10,16,36};
    for(unsigned p=0;p<sizeof(prefixes)/sizeof(*prefixes);p++)
        for(unsigned k=0;k<sizeof(tails)/sizeof(*tails);k++)
            for(unsigned bits=0;bits<=80;bits++)
                for(unsigned pattern=0;pattern<3;pattern++) {
                    char text[100];
                    strcpy(text,prefixes[p]);
                    unsigned start=(unsigned)strlen(text);
                    for(unsigned i=0;i<bits;i++)
                        text[start+i]=pattern==0?'1':pattern==1?(i?'0':'1'):'0';
                    strcpy(text+start+bits,tails[k]);
                    for(unsigned j=0;j<sizeof(bases)/sizeof(*bases);j++) {
                        check(text,bases[j]);
                        ++total;
                    }
                }
    printf("Native C23 numeric conversion: %u inputs across signed/unsigned variants, value/end/errno parity PASS\n",total);
}
