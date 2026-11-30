#include "clock.h"
#ifndef EIDOLON_CLOCK_HOST
#include "x86_io.h"
#endif

static int64_t floor_div(int64_t a,int64_t b) { return a/b-((a%b!=0)&&((a<0)!=(b<0))); }

int64_t clk_days_from_civil(int64_t y,unsigned m,unsigned d) {
    y-=m<=2;
    const int64_t era=floor_div(y,400);
    const int64_t yoe=y-era*400;
    const int64_t doy=(153*(int64_t)(m>2?m-3:m+9)+2)/5+(int64_t)d-1;
    const int64_t doe=yoe*365+yoe/4-yoe/100+doy;
    return era*146097+doe-719468;
}

void clk_civil_from_days(int64_t z,int64_t *year,unsigned *month,unsigned *day) {
    z+=719468;
    const int64_t era=floor_div(z,146097);
    const int64_t doe=z-era*146097;
    const int64_t yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    const int64_t doy=doe-(365*yoe+yoe/4-yoe/100);
    const int64_t mp=(5*doy+2)/153;
    const unsigned m=(unsigned)(mp<10?mp+3:mp-9);
    *day=(unsigned)(doy-(153*mp+2)/5+1);
    *month=m;
    *year=yoe+era*400+(m<=2);
}

static unsigned month_days(int64_t y,unsigned m) {
    static const uint8_t days[12]={31,28,31,30,31,30,31,31,30,31,30,31};
    const int leap=(y%4==0 && y%100!=0) || y%400==0;
    return days[m-1]+(m==2 && leap);
}

int clk_civil_valid(const clk_civil *c) {
    return c->year>=1 && c->year<=9999 && c->month>=1 && c->month<=12 &&
           c->day>=1 && c->day<=month_days(c->year,c->month) &&
           c->hour<24 && c->minute<60 && c->second<60;
}

int64_t clk_unix_from_civil(const clk_civil *c) {
    return clk_days_from_civil(c->year,c->month,c->day)*86400+
           (int64_t)(c->hour*3600+c->minute*60+c->second);
}

void clk_civil_from_unix(int64_t t,clk_civil *c,unsigned *weekday,unsigned *yearday) {
    const int64_t days=floor_div(t,86400);
    const int64_t secs=t-days*86400;
    clk_civil_from_days(days,&c->year,&c->month,&c->day);
    c->hour=(unsigned)(secs/3600); c->minute=(unsigned)(secs/60%60); c->second=(unsigned)(secs%60);
    if(weekday) *weekday=(unsigned)(days-floor_div(days+4,7)*7+4);
    if(yearday) *yearday=(unsigned)(days-clk_days_from_civil(c->year,1,1));
}

static int field(uint8_t raw,int binary,unsigned *out) {
    if(binary) { *out=raw; return 1; }
    if((raw&15)>9 || (raw>>4)>9) return 0;
    *out=(raw>>4)*10u+(raw&15u);
    return 1;
}

int clk_rtc_decode(const clk_rtc_raw *r,clk_civil *c,unsigned *century) {
    const int binary=(r->status_b&4)!=0, h24=(r->status_b&2)!=0;
    unsigned sec,min,hour,day,mon,year,cent;
    const int pm=!h24 && (r->hour&0x80);
    if(!field(r->second,binary,&sec) || !field(r->minute,binary,&min) ||
       !field((uint8_t)(h24?r->hour:r->hour&0x7f),binary,&hour) || !field(r->day,binary,&day) ||
       !field(r->month,binary,&mon) || !field(r->year,binary,&year) || year>99) return 0;
    if(!h24) {
        if(hour<1 || hour>12) return 0;
        hour=hour%12+(pm?12u:0u);
    }
    *century=CLK_CENTURY_RTC;
    if(!field(r->century,binary,&cent) || cent<19 || cent>99) {
        cent=20; *century=CLK_CENTURY_ASSUMED;
    }
    c->year=(int64_t)cent*100+year; c->month=mon; c->day=day;
    c->hour=hour; c->minute=min; c->second=sec;
    return clk_civil_valid(c);
}

uint64_t clk_mult(uint64_t hz) {
    if(hz<UINT64_C(1000000) || hz>UINT64_C(100000000000)) return 0;
    return (UINT64_C(1000000000)<<32)/hz;
}

uint64_t clk_scale(uint64_t ticks,uint64_t mult) {
    /* (ticks * mult) >> 32 without 128-bit arithmetic; every partial
       product has two 32-bit factors. */
    const uint64_t th=ticks>>32, tl=ticks&0xffffffffu, mh=mult>>32, ml=mult&0xffffffffu;
    return ((th*mh)<<32)+th*ml+tl*mh+((tl*ml)>>32);
}

uint64_t clk_hz_from_samples(uint64_t t[CLK_SAMPLES],uint64_t interval_ns) {
    for(unsigned i=1;i<CLK_SAMPLES;i++)
        for(unsigned k=i;k && t[k-1]>t[k];k--) { const uint64_t x=t[k]; t[k]=t[k-1]; t[k-1]=x; }
    if(!interval_ns) return 0;
    for(unsigned i=0;i+1<CLK_SAMPLES;i++) {
        if(!t[i] || t[i+1]-t[i]>t[i]/100) continue;
        if(t[i]>UINT64_MAX/UINT64_C(1000000000)) return 0;
        const uint64_t hz=t[i]*UINT64_C(1000000000)/interval_ns;
        return clk_mult(hz)?hz:0;
    }
    return 0;
}

#ifndef EIDOLON_CLOCK_HOST
static uint64_t tsc(void) {
    uint32_t lo,hi;
    __asm__ volatile("lfence; rdtsc":"=a"(lo),"=d"(hi)::"memory");
    return ((uint64_t)hi<<32)|lo;
}

/* PIT channel 2, mode 0, one 50 ms count. Returns TSC ticks, or 0 when
   the PIT output never rises within 5e9 ticks: one to a few seconds at
   plausible rates, which is long enough for a slow emulator and short
   enough that a platform with the PIT gated off does not stall boot. */
static uint64_t pit_interval(unsigned count) {
    const uint8_t saved=x86_in8(0x61)&3;
    x86_out8(0x61,0);           /* gate low, speaker disconnected */
    x86_out8(0x43,0xb0);        /* channel 2, lo/hi, mode 0 */
    x86_out8(0x42,(uint8_t)count);
    x86_out8(0x42,(uint8_t)(count>>8));
    const uint64_t start=tsc();
    x86_out8(0x61,1);           /* gate high: counting starts */
    uint64_t now=start;
    while(!(x86_in8(0x61)&0x20)) {
        now=tsc();
        if(now-start>UINT64_C(5000000000)) { now=start; break; }
        __asm__ volatile("pause");
    }
    x86_out8(0x61,saved);
    return now-start;
}

static uint8_t cmos(uint8_t reg) {
    x86_out8(0x70,reg);
    return x86_in8(0x71);
}

static int rtc_snapshot(clk_rtc_raw *r,unsigned century) {
    for(unsigned spin=0;spin<1000000 && (cmos(0x0a)&0x80);spin++) __asm__ volatile("pause");
    if(cmos(0x0a)&0x80) return 0;
    r->second=cmos(0x00); r->minute=cmos(0x02); r->hour=cmos(0x04);
    r->day=cmos(0x07); r->month=cmos(0x08); r->year=cmos(0x09);
    r->century=century?cmos((uint8_t)century):0xff; r->status_b=cmos(0x0b);
    return 1;
}

static int same(const clk_rtc_raw *a,const clk_rtc_raw *b) {
    return a->second==b->second && a->minute==b->minute && a->hour==b->hour && a->day==b->day &&
           a->month==b->month && a->year==b->year && a->century==b->century && a->status_b==b->status_b;
}

static unsigned invariant_tsc(void) {
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000u),"c"(0));
    if(a<0x80000007u) return 0;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000007u),"c"(0));
    return (d>>8)&1;
}

unsigned clk_century_index(int century_register) {
    return century_register>=CLK_CENTURY_FIRST && century_register<=CLK_CENTURY_LAST?
        (unsigned)century_register:0;
}

int clk_rtc_unix(unsigned century_register,int64_t *seconds,unsigned *century) {
    /* Two identical snapshots outside an update cycle are one instant. */
    clk_rtc_raw a,b;
    for(unsigned tries=0;tries<8;tries++) {
        if(!rtc_snapshot(&a,century_register) || !rtc_snapshot(&b,century_register)) continue;
        if(!same(&a,&b)) continue;
        clk_civil c;
        unsigned decoded;
        if(!clk_rtc_decode(&a,&c,&decoded)) return 0;
        if(century) *century=century_register?decoded:CLK_CENTURY_ASSUMED;
        *seconds=clk_unix_from_civil(&c);
        return 1;
    }
    return 0;
}

void clk_init(clk_state *s,int century_register) {
    enum { COUNT=59659 }; /* 50 ms at 1.193182 MHz */
    const uint64_t interval=(uint64_t)COUNT*UINT64_C(1000000000)/1193182;
    uint64_t ticks[CLK_SAMPLES];
    *s=(clk_state){0};
    /* Up to three rounds; a round costs 250 ms. A PIT that never fires is
       not retried: every further attempt would wait out the full bound. */
    unsigned dead=0;
    for(unsigned round=0;round<3 && !s->hz && !dead;round++) {
        for(unsigned i=0;i<CLK_SAMPLES && !dead;i++) dead=!(ticks[i]=pit_interval(COUNT));
        if(!dead) s->hz=clk_hz_from_samples(ticks,interval);
    }
    s->mult=clk_mult(s->hz);
    s->tsc0=tsc();
    s->calibrated=s->mult!=0;
    s->invariant=invariant_tsc();
    s->century_register=clk_century_index(century_register);
    if(clk_rtc_unix(s->century_register,&s->wall0,&s->century)) {
        s->wall_tsc=tsc();
        s->wall_valid=s->calibrated;
    }
}

uint64_t clk_monotonic_ns(const clk_state *s) {
    return s->calibrated?clk_scale(tsc()-s->tsc0,s->mult):0;
}

int clk_wall(const clk_state *s,int64_t *seconds,uint32_t *nanoseconds) {
    if(!s->wall_valid) return 0;
    const uint64_t ns=clk_scale(tsc()-s->wall_tsc,s->mult);
    *seconds=s->wall0+(int64_t)(ns/UINT64_C(1000000000));
    if(nanoseconds) *nanoseconds=(uint32_t)(ns%UINT64_C(1000000000));
    return 1;
}
#endif
