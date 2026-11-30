#ifndef EIDOLON_CLOCK_H
#define EIDOLON_CLOCK_H
#include <stdint.h>

/* Kernel time. Two clocks with different promises:
 *
 * - Monotonic: nanoseconds since calibration, from the TSC scaled by a
 *   frequency measured against the PIT's fixed 1.193182 MHz input. It never
 *   goes backwards on one CPU and says nothing about the date.
 * - Wall: UTC seconds since 1970, read once from the CMOS real-time clock
 *   and then advanced by the monotonic clock. Accurate to about a second;
 *   there is no network time, no leap-second table and no time zone. It is
 *   unavailable, not guessed, when the RTC holds an impossible date.
 *
 * The conversion and decoding functions are pure and host-tested. */

typedef struct { int64_t year; unsigned month, day, hour, minute, second; } clk_civil;
typedef struct { uint8_t second, minute, hour, day, month, year, century, status_b; } clk_rtc_raw;
/* Valid CMOS century indexes: after the clock registers (0x00-0x0d), in
   the first bank that ports 0x70 and 0x71 reach. */
enum { CLK_CENTURY_FIRST=0x0e, CLK_CENTURY_LAST=0x7f };
enum clk_century { CLK_CENTURY_RTC, CLK_CENTURY_ASSUMED };

int64_t clk_days_from_civil(int64_t year,unsigned month,unsigned day);
void clk_civil_from_days(int64_t days,int64_t *year,unsigned *month,unsigned *day);
int clk_civil_valid(const clk_civil *);
int64_t clk_unix_from_civil(const clk_civil *);
/* weekday 0 = Sunday; yearday 0 = 1 January. Either may be null. */
void clk_civil_from_unix(int64_t,clk_civil *,unsigned *weekday,unsigned *yearday);
/* Decode BCD or binary, 12- or 24-hour registers. A century register that
   is not a valid value from 19 to 99 is ignored and 20 is assumed, reported
   through *century. Returns 1 for a valid date. */
int clk_rtc_decode(const clk_rtc_raw *,clk_civil *,unsigned *century);

typedef struct {
    uint64_t tsc0, hz, mult, wall_tsc;
    int64_t wall0;
    unsigned calibrated, wall_valid, century;
    /* The CMOS index read for the century, or 0 when none was usable. */
    unsigned century_register;
    /* CPUID says the TSC rate is constant across power states. Without it
       the monotonic clock may drift when the processor changes frequency. */
    unsigned invariant;
} clk_state;
/* The scale for a measured frequency: ns = (ticks * mult) >> 32. */
uint64_t clk_mult(uint64_t hz);
uint64_t clk_scale(uint64_t ticks,uint64_t mult);
/* Tick counts over CLK_SAMPLES equal PIT intervals. Interruptions (a
   descheduled virtual CPU, an SMI) only ever lengthen a measurement, so
   the estimate is the shortest sample that a second sample confirms
   within 1%. Returns 0 when no two samples agree or the rate is
   implausible. Sorts the array in place. */
enum { CLK_SAMPLES=5 };
uint64_t clk_hz_from_samples(uint64_t ticks[CLK_SAMPLES],uint64_t interval_ns);

#ifndef EIDOLON_CLOCK_HOST
/* Single CPU, early boot, before the line editor uses PIT channel 2.
   century_register is the FADT's CMOS index (0 or -1 for none). Without a
   usable one no CMOS byte is guessed at: the century is assumed to be 20
   and reported as assumed. */
void clk_init(clk_state *,int century_register);
/* The usable CMOS century index for a FADT value, or 0 for none. */
unsigned clk_century_index(int century_register);
/* One validated real-time clock reading in Unix seconds, without TSC
   calibration: for short-lived kernels that need a date, not a timer.
   Second resolution. Returns 0 when the RTC holds no valid date. */
int clk_rtc_unix(unsigned century_register,int64_t *seconds,unsigned *century);
uint64_t clk_monotonic_ns(const clk_state *);
/* 1 with UTC seconds and nanoseconds, 0 when wall time is unavailable. */
int clk_wall(const clk_state *,int64_t *seconds,uint32_t *nanoseconds);
#endif
#endif
