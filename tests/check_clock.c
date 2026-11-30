#define EIDOLON_CLOCK_HOST 1
#include "clock.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); exit(1); } } while(0)

static int leap(int64_t y) { return (y%4==0 && y%100!=0) || y%400==0; }
static unsigned dim(int64_t y,unsigned m) {
    static const unsigned d[12]={31,28,31,30,31,30,31,31,30,31,30,31};
    return d[m-1]+(m==2 && leap(y));
}
static clk_civil at(int64_t y,unsigned mo,unsigned d,unsigned h,unsigned mi,unsigned s) {
    return (clk_civil){y,mo,d,h,mi,s};
}
static int same(const clk_civil *a,const clk_civil *b) {
    return a->year==b->year && a->month==b->month && a->day==b->day &&
           a->hour==b->hour && a->minute==b->minute && a->second==b->second;
}

int main(void) {
    /* Walk every day from year 1 to 9999 against a naive calendar. */
    int64_t y=1; unsigned m=1,d=1;
    const int64_t first=clk_days_from_civil(1,1,1);
    for(int64_t day=first;y<10000;day++) {
        int64_t gy; unsigned gm,gd;
        clk_civil_from_days(day,&gy,&gm,&gd);
        CHECK(gy==y && gm==m && gd==d);
        CHECK(clk_days_from_civil(y,m,d)==day);
        if(++d>dim(y,m)) { d=1; if(++m>12) { m=1; ++y; } }
    }

    clk_civil c=at(1970,1,1,0,0,0), out;
    unsigned wd,yd;
    CHECK(clk_unix_from_civil(&c)==0);
    clk_civil_from_unix(0,&out,&wd,&yd);
    CHECK(same(&out,&c) && wd==4 && yd==0);
    c=at(2038,1,19,3,14,8);
    CHECK(clk_unix_from_civil(&c)==INT64_C(2147483648));
    c=at(2024,2,29,12,34,56);
    CHECK(clk_unix_from_civil(&c)==INT64_C(1709210096));
    clk_civil_from_unix(INT64_C(1709210096),&out,&wd,&yd);
    CHECK(same(&out,&c) && wd==4 && yd==59);
    clk_civil_from_unix(-1,&out,&wd,&yd);
    c=at(1969,12,31,23,59,59);
    CHECK(same(&out,&c) && wd==3 && yd==364);
    c=at(9999,12,31,23,59,59);
    CHECK(clk_unix_from_civil(&c)==INT64_C(253402300799));
    clk_civil_from_unix(INT64_C(253402300799),&out,&wd,&yd);
    CHECK(same(&out,&c) && wd==5 && yd==364);
    c=at(2023,2,29,0,0,0); CHECK(!clk_civil_valid(&c));
    c=at(2000,2,29,0,0,0); CHECK(clk_civil_valid(&c));
    c=at(2100,2,29,0,0,0); CHECK(!clk_civil_valid(&c));
    c=at(2024,4,31,0,0,0); CHECK(!clk_civil_valid(&c));
    c=at(2024,1,1,24,0,0); CHECK(!clk_civil_valid(&c));
    c=at(2024,1,1,0,0,60); CHECK(!clk_civil_valid(&c));

    unsigned century;
    clk_rtc_raw r={.second=0x56,.minute=0x34,.hour=0x12,.day=0x29,.month=0x02,.year=0x24,.century=0x20,.status_b=0x02};
    CHECK(clk_rtc_decode(&r,&out,&century) && century==CLK_CENTURY_RTC);
    c=at(2024,2,29,12,34,56); CHECK(same(&out,&c));
    r.century=0xff;
    CHECK(clk_rtc_decode(&r,&out,&century) && century==CLK_CENTURY_ASSUMED && out.year==2024);
    r.century=0x19; r.year=0x99; r.day=0x28;
    CHECK(clk_rtc_decode(&r,&out,&century) && out.year==1999 && century==CLK_CENTURY_RTC);
    r=(clk_rtc_raw){.second=0x00,.minute=0x00,.hour=0x81,.day=0x01,.month=0x01,.year=0x40,.century=0x20,.status_b=0x00};
    CHECK(clk_rtc_decode(&r,&out,&century) && out.hour==13);   /* 1 PM */
    r.hour=0x12; CHECK(clk_rtc_decode(&r,&out,&century) && out.hour==0);   /* 12 AM */
    r.hour=0x92; CHECK(clk_rtc_decode(&r,&out,&century) && out.hour==12);  /* 12 PM */
    r.hour=0x00; CHECK(!clk_rtc_decode(&r,&out,&century));
    r=(clk_rtc_raw){.second=59,.minute=7,.hour=23,.day=31,.month=12,.year=99,.century=20,.status_b=0x06};
    CHECK(clk_rtc_decode(&r,&out,&century));
    c=at(2099,12,31,23,7,59); CHECK(same(&out,&c));
    r.status_b=0x02; r.second=0x5a;
    CHECK(!clk_rtc_decode(&r,&out,&century));                  /* bad BCD */
    r=(clk_rtc_raw){.second=0,.minute=0,.hour=0,.day=0x30,.month=0x02,.year=0x24,.century=0x20,.status_b=0x02};
    CHECK(!clk_rtc_decode(&r,&out,&century));                  /* 30 February */
    r.day=0x01; r.month=0x13; CHECK(!clk_rtc_decode(&r,&out,&century));

    CHECK(!clk_mult(999999) && !clk_mult(UINT64_C(100000000001)));
    CHECK(clk_mult(1000000) && clk_mult(UINT64_C(100000000000)));
    const uint64_t rates[]={1000000,1193182,UINT64_C(2112345678),UINT64_C(3000000000),UINT64_C(100000000000)};
    for(unsigned i=0;i<sizeof(rates)/sizeof(*rates);i++) {
        const uint64_t mult=clk_mult(rates[i]);
        const uint64_t ticks[]={0,1,rates[i],rates[i]*3600,UINT64_C(0x123456789abcdef),UINT64_MAX/1000};
        for(unsigned k=0;k<sizeof(ticks)/sizeof(*ticks);k++) {
            const unsigned __int128 want=((unsigned __int128)ticks[k]*mult)>>32;
            if(want>>64) continue;
            CHECK(clk_scale(ticks[k],mult)==(uint64_t)want);
        }
        const uint64_t second=clk_scale(rates[i],mult);
        CHECK(second<=UINT64_C(1000000000) && second>=UINT64_C(999999950)); /* 50 ppb */
    }

    /* Delays only lengthen samples: the shortest confirmed sample wins. */
    uint64_t good[CLK_SAMPLES]={150900000,150000000,190000000,150100000,400000000};
    CHECK(clk_hz_from_samples(good,50000000)==UINT64_C(3000000000));
    CHECK(good[0]==150000000 && good[4]==400000000);
    /* An unconfirmed short outlier is skipped for the next agreeing pair. */
    uint64_t outlier[CLK_SAMPLES]={100000000,150000000,150100000,170000000,180000000};
    CHECK(clk_hz_from_samples(outlier,50000000)==UINT64_C(3000000000));
    uint64_t scattered[CLK_SAMPLES]={100000000,120000000,140000000,160000000,180000000};
    CHECK(!clk_hz_from_samples(scattered,50000000));
    uint64_t none[CLK_SAMPLES]={0}, slow[CLK_SAMPLES]={10,10,10,10,10};
    CHECK(!clk_hz_from_samples(none,50000000) && !clk_hz_from_samples(slow,50000000));
    CHECK(!clk_hz_from_samples(good,0));
    puts("Clock: proleptic calendar years 1-9999, Unix conversion, RTC decoding, TSC scaling PASS");
    return 0;
}
