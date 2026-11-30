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

/* These replace only Luau's default PRNG seed inputs. math.random stays a
   non-cryptographic PCG32; its seed comes from kernel entropy when the
   kernel has a healthy source, and from the TSC otherwise. */
static uint64_t seed_ticks(void) {
    unsigned lo,hi;
    __asm__ volatile("lfence; rdtsc":"=a"(lo),"=d"(hi)::"memory");
    return ((uint64_t)hi<<32)|lo;
}
time_t eid_seed_time(time_t *out) {
    uint64_t seed=0;
    if(!en_random(&seed,sizeof(seed))) seed=seed_ticks();
    time_t t=(time_t)(seed&INT64_MAX);
    if(out) *out=t;
    return t;
}
clock_t eid_seed_clock(void) { return (clock_t)(seed_ticks()&INT64_MAX); }

/* The Luau os library over the kernel clocks. Eidolon has no time zones:
   local time is UTC, %Z prints UTC and %z prints +0000. The C locale is
   the only locale. */
#define EIDOLON_CLOCK_HOST 1
#include "../src/clock.c"

time_t eid_os_time(time_t *out) {
    gu_time now;
    time_t t=en_clock(GU_CLOCK_WALL,&now)?(time_t)now.seconds:(time_t)-1;
    if(out) *out=t;
    return t;
}
double eid_difftime(time_t a,time_t b) { return (double)a-(double)b; }

struct tm *eid_gmtime_r(const time_t *t,struct tm *out) {
    const clk_civil low={1,1,1,0,0,0}, high={9999,12,31,23,59,59};
    /* -1 is time()'s failure value; os.date() without a time must not
       print 1969-12-31 when the wall clock is unavailable. */
    if(!t || !out || *t==(time_t)-1 || *t<clk_unix_from_civil(&low) || *t>clk_unix_from_civil(&high)) return 0;
    clk_civil c;
    unsigned wday,yday;
    clk_civil_from_unix((int64_t)*t,&c,&wday,&yday);
    *out=(struct tm){.tm_sec=(int)c.second,.tm_min=(int)c.minute,.tm_hour=(int)c.hour,
                     .tm_mday=(int)c.day,.tm_mon=(int)c.month-1,.tm_year=(int)(c.year-1900),
                     .tm_wday=(int)wday,.tm_yday=(int)yday,.tm_isdst=0};
    return out;
}
struct tm *eid_localtime_r(const time_t *t,struct tm *out) { return eid_gmtime_r(t,out); }

static const char *const day_names[7]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
static const char *const month_names[12]={"January","February","March","April","May","June","July",
                                          "August","September","October","November","December"};
typedef struct { char *out; size_t cap, n; int full; } fmt_buf;
static void put(fmt_buf *b,const char *s,size_t n) {
    for(size_t i=0;i<n;i++) {
        if(b->n+1>=b->cap) { b->full=1; return; }
        b->out[b->n++]=s[i];
    }
}
static void put_text(fmt_buf *b,const char *s) { put(b,s,strlen(s)); }
static void put_number(fmt_buf *b,long long v,unsigned width,char pad) {
    char d[24];
    unsigned n=0;
    const int negative=v<0;
    unsigned long long u=negative?0ull-(unsigned long long)v:(unsigned long long)v;
    do { d[n++]=(char)('0'+u%10); u/=10; } while(u);
    while(n<width) d[n++]=pad;
    if(negative) put(b,"-",1);
    while(n) put(b,&d[--n],1);
}
static void format(fmt_buf *b,const char *f,const struct tm *tm);
static void conversion(fmt_buf *b,char c,const struct tm *tm) {
    const int wday=tm->tm_wday>=0 && tm->tm_wday<7?tm->tm_wday:0;
    const int mon=tm->tm_mon>=0 && tm->tm_mon<12?tm->tm_mon:0;
    switch(c) {
    case 'a': put(b,day_names[wday],3); break;
    case 'A': put_text(b,day_names[wday]); break;
    case 'b': put(b,month_names[mon],3); break;
    case 'B': put_text(b,month_names[mon]); break;
    case 'c': format(b,"%a %b ",tm); put_number(b,tm->tm_mday,2,' '); format(b," %H:%M:%S %Y",tm); break;
    case 'd': put_number(b,tm->tm_mday,2,'0'); break;
    case 'H': put_number(b,tm->tm_hour,2,'0'); break;
    case 'I': put_number(b,tm->tm_hour%12?tm->tm_hour%12:12,2,'0'); break;
    case 'j': put_number(b,tm->tm_yday+1,3,'0'); break;
    case 'm': put_number(b,tm->tm_mon+1,2,'0'); break;
    case 'M': put_number(b,tm->tm_min,2,'0'); break;
    case 'p': put_text(b,tm->tm_hour<12?"AM":"PM"); break;
    case 'S': put_number(b,tm->tm_sec,2,'0'); break;
    case 'U': put_number(b,(tm->tm_yday+7-wday)/7,2,'0'); break;
    case 'w': put_number(b,wday,1,'0'); break;
    case 'W': put_number(b,(tm->tm_yday+7-(wday+6)%7)/7,2,'0'); break;
    case 'x': format(b,"%m/%d/%y",tm); break;
    case 'X': format(b,"%H:%M:%S",tm); break;
    case 'y': put_number(b,((tm->tm_year+1900)%100+100)%100,2,'0'); break;
    case 'Y': put_number(b,(long long)tm->tm_year+1900,1,'0'); break;
    case 'z': put_text(b,"+0000"); break;
    case 'Z': put_text(b,"UTC"); break;
    case '%': put(b,"%",1); break;
    default: { char raw[2]={'%',c}; put(b,raw,2); }
    }
}
static void format(fmt_buf *b,const char *f,const struct tm *tm) {
    for(;*f;f++) {
        if(*f!='%' || !f[1]) put(b,f,1);
        else conversion(b,*++f,tm);
    }
}
/* C-locale strftime over the conversions Luau's os.date accepts. */
size_t eid_strftime(char *restrict out,size_t cap,const char *restrict f,const struct tm *restrict tm) {
    if(!out || !cap || !f || !tm) return 0;
    fmt_buf b={out,cap,0,0};
    format(&b,f,tm);
    if(b.full) { out[0]=0; return 0; }
    out[b.n]=0;
    return b.n;
}
