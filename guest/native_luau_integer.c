/* Bridge the GCC host headers' C23 integer symbols to the native C runtime.
 * Older musl strto* remains the implementation for every non-binary token. */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#ifdef EID_NATIVE_INTEGER_TEST
#define C23(name) eid_test_##name
#else
#define C23(name) __isoc23_##name
#endif

static const char *binary_digits(const char *text,int base,int *negative) {
    if(base!=0 && base!=2) return NULL;
    while(isspace((unsigned char)*text)) ++text;
    *negative=*text=='-';
    if(*negative || *text=='+') ++text;
    if(text[0]!='0' || (text[1]!='b' && text[1]!='B') ||
       (text[2]!='0' && text[2]!='1')) return NULL;
    return text+2;
}

static unsigned long long magnitude(const char *p,char **end,unsigned long long limit,int *overflow) {
    unsigned long long result=0;
    *overflow=0;
    for(;*p=='0' || *p=='1';++p) {
        unsigned bit=(unsigned)(*p-'0');
        if(result>(limit-bit)/2) *overflow=1;
        if(!*overflow) result=result*2+bit;
    }
    if(end) *end=(char*)p;
    if(*overflow) errno=ERANGE;
    return *overflow?limit:result;
}

unsigned long C23(strtoul)(const char *s,char **end,int base) {
    int negative,overflow;
    const char *digits=binary_digits(s,base,&negative);
    if(!digits) return strtoul(s,end,base);
    unsigned long n=(unsigned long)magnitude(digits,end,ULONG_MAX,&overflow);
    return negative && !overflow?0UL-n:n;
}

unsigned long long C23(strtoull)(const char *s,char **end,int base) {
    int negative,overflow;
    const char *digits=binary_digits(s,base,&negative);
    if(!digits) return strtoull(s,end,base);
    unsigned long long n=magnitude(digits,end,ULLONG_MAX,&overflow);
    return negative && !overflow?0ULL-n:n;
}

long C23(strtol)(const char *s,char **end,int base) {
    int negative,overflow;
    const char *digits=binary_digits(s,base,&negative);
    if(!digits) return strtol(s,end,base);
    unsigned long long limit=(unsigned long long)LONG_MAX+(unsigned)negative;
    unsigned long long n=magnitude(digits,end,limit,&overflow);
    if(!negative) return (long)n;
    return n==limit?LONG_MIN:-(long)n;
}
