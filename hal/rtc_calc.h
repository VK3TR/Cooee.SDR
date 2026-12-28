/* rtc_calc.h — reading the RTC calendar, and its registers to UTC milliseconds. Header only, so the
 * host tests build it (host/test_rtc_calc.c models the register locking).
 *
 * The read order is the one RM0433 (STM32H743 reference manual, "Reading the calendar") requires:
 * a read of RTC_SSR locks RTC_TR and RTC_DR, and a read of RTC_TR locks RTC_DR, until RTC_DR is read.
 * So SSR, TR, DR, once each, give one consistent time, and leave nothing locked. A read of TR after
 * DR (the old "read TR twice and compare") locks DR again and leaves it locked: the next call then
 * got the date of the call before, a day behind for the first read after midnight. */
#ifndef RTC_CALC_H
#define RTC_CALC_H
#include <stdbool.h>
#include <stdint.h>

enum { RTC_CAL_SSR, RTC_CAL_TR, RTC_CAL_DR };

/* rd(reg): one read of RTC_SSR, RTC_TR or RTC_DR */
static inline void rtc_cal_read(uint32_t (*rd)(int reg), uint32_t *ss, uint32_t *tr, uint32_t *dr)
{
    *ss = rd(RTC_CAL_SSR);
    *tr = rd(RTC_CAL_TR);
    *dr = rd(RTC_CAL_DR);
}

static inline uint32_t rtc_cal_bcd2(uint32_t v) { return (v >> 4) * 10u + (v & 0xfu); }

/* days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant) */
static inline int64_t rtc_days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

/* TR, DR, SSR and PREDIV_S to UTC ms; false for a date the calendar cannot hold. After a shift
 * (rtc_write_ms's SHIFTR) SS can exceed PREDIV_S for up to a second: the time is then that much
 * before TR's second (RM0433, RTC_SSR). So the fraction is signed. */
static inline bool rtc_cal_to_ms(uint32_t tr, uint32_t dr, uint32_t ss, uint32_t prediv_s, int64_t *utc_ms)
{
    const int y = 2000 + (int)rtc_cal_bcd2(dr >> 16 & 0xffu);
    const unsigned mo = rtc_cal_bcd2(dr >> 8 & 0x1fu), d = rtc_cal_bcd2(dr & 0x3fu);
    const uint32_t h = rtc_cal_bcd2(tr >> 16 & 0x3fu), mi = rtc_cal_bcd2(tr >> 8 & 0x7fu), s = rtc_cal_bcd2(tr & 0x7fu);
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    const int64_t days = rtc_days_from_civil(y, mo, d);
    int64_t ms = (((days * 24 + h) * 60 + mi) * 60 + s) * 1000;
    ms += ((int64_t)prediv_s - (int64_t)(ss & 0xffffu)) * 1000 / ((int64_t)prediv_s + 1);
    *utc_ms = ms;
    return true;
}
#endif
