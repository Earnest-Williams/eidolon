/* Process-local C hooks. The numeric and printf engine is pinned musl;
   terminal I/O never uses Linux file descriptors or syscalls. */
#include "native_user.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <time.h>
#include <wchar.h>

static int error_code;
static char output_handle, error_handle;
#undef stdout
#undef stderr
FILE *stdout=(FILE *)(void *)&output_handle;
FILE *stderr=(FILE *)(void *)&error_handle;

int *__errno_location(void) { return &error_code; }
int *___errno_location(void) { return &error_code; }
_Noreturn void abort(void) { en_exit(1); }
size_t __wrap_fwrite(const void *p,size_t size,size_t count,FILE *f) {
    if(f!=stdout && f!=stderr) return 0;
    if(!size) return 0;
    if(count>GU_CONSOLE_BYTES/size) return 0;
    return en_write(p,size*count)?count:0;
}
int fputc(int c,FILE *f) {
    const unsigned char b=(unsigned char)c;
    return __wrap_fwrite(&b,1,1,f)==1?b:EOF;
}
int fprintf(FILE *f,const char *fmt,...) {
    char buf[1024];
    va_list ap;
    va_start(ap,fmt);
    int n=vsnprintf(buf,sizeof(buf),fmt,ap);
    va_end(ap);
    if(n<0 || (size_t)n>=sizeof(buf)) return -1;
    return __wrap_fwrite(buf,1,(size_t)n,f)==(size_t)n?n:-1;
}


/* musl vsnprintf uses an unlocked memory stream. Any attempt to use a
   locking stdio stream is outside this single-thread native profile. */
int __lockfile(FILE *f) { (void)f; en_exit(1); }
void __unlockfile(FILE *f) { (void)f; en_exit(1); }

/* Fixed UTF-8 encoding, no per-thread locale or TLS. */
size_t wcrtomb(char *restrict s,wchar_t w,mbstate_t *restrict state) {
    (void)state;
    if(!s) return 1;
    unsigned cp=(unsigned)w;
    if(cp<0x80) { *s=(char)cp; return 1; }
    if(cp>=0x110000 || (cp>=0xd800 && cp<=0xdfff)) {
        error_code=EILSEQ;
        return (size_t)-1;
    }
    unsigned n=cp<0x800?2:cp<0x10000?3:4;
    static const unsigned lead[]={0,0,0xc0,0xe0,0xf0};
    for(unsigned i=n-1;i;i--) { s[i]=(char)(0x80|(cp&63)); cp>>=6; }
    s[0]=(char)(lead[n]|cp);
    return n;
}

char *strerror(int e) {
    switch(e) {
#define E(n,s) case n: return (char *)s;
#include "__strerror.h"
#undef E
    default: return (char *)"No error information";
    }
}

/* These replace only Luau's default PRNG seed inputs, not libc time APIs.
   They are not a wall clock and not cryptographic randomness. */
static uint64_t seed_ticks(void) {
    unsigned lo,hi;
    __asm__ volatile("lfence; rdtsc":"=a"(lo),"=d"(hi)::"memory");
    return ((uint64_t)hi<<32)|lo;
}
time_t eid_seed_time(time_t *out) {
    time_t t=(time_t)(seed_ticks()&INT64_MAX);
    if(out) *out=t;
    return t;
}
clock_t eid_seed_clock(void) { return (clock_t)(seed_ticks()&INT64_MAX); }
