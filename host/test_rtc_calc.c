/* test_rtc_calc.c — the RTC calendar read (hal/rtc_calc.h) against a model of the STM32H7 RTC's
 * shadow-register locking (RM0433, "Reading the calendar"): a read of SSR locks TR and DR, a read of
 * TR locks DR, and a read of DR unlocks both. A locked register keeps the value it had when locked. */
#include <stdio.h>
#include <stdlib.h>
#include "rtc_calc.h"

#define PREDIV_S 255u

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

/* the model: the live calendar, and what each shadow register shows */
static int64_t s_now_ms;                  /* the live time */
static bool s_tr_locked, s_dr_locked;
static uint32_t s_tr_held, s_dr_held;

static uint32_t tobcd(uint32_t v) { return (v / 10u) << 4 | (v % 10u); }
static void civil(int64_t z, int *y, unsigned *m, unsigned *d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yoe + era * 400) + (*m <= 2);
}
static uint32_t live_tr(void)
{
    const int64_t sec = s_now_ms / 1000;
    const uint32_t tod = (uint32_t)(sec % 86400);
    return tobcd(tod / 3600) << 16 | tobcd(tod / 60 % 60) << 8 | tobcd(tod % 60);
}
static uint32_t live_dr(void)
{
    int y; unsigned m, d;
    civil(s_now_ms / 1000 / 86400, &y, &m, &d);
    return tobcd((unsigned)(y - 2000)) << 16 | tobcd(m) << 8 | tobcd(d);
}
static uint32_t live_ss(void)
{
    /* SS counts down from PREDIV_S through the second */
    const uint32_t frac = (uint32_t)(s_now_ms % 1000);
    return PREDIV_S - frac * (PREDIV_S + 1u) / 1000u;
}
static uint32_t rd(int reg)
{
    switch (reg) {
    case RTC_CAL_SSR:
        if (!s_tr_locked) { s_tr_held = live_tr(); s_tr_locked = true; }
        if (!s_dr_locked) { s_dr_held = live_dr(); s_dr_locked = true; }
        return live_ss();
    case RTC_CAL_TR: {
        const uint32_t v = s_tr_locked ? s_tr_held : live_tr();
        s_tr_locked = false;
        if (!s_dr_locked) { s_dr_held = live_dr(); s_dr_locked = true; }
        return v;
    }
    default: {
        const uint32_t v = s_dr_locked ? s_dr_held : live_dr();
        s_dr_locked = s_tr_locked = false;
        return v;
    }
    }
}
static int64_t read_ms(void)
{
    uint32_t ss, tr, dr;
    rtc_cal_read(rd, &ss, &tr, &dr);
    int64_t ms = -1;
    CHECK(rtc_cal_to_ms(tr, dr, ss, PREDIV_S, &ms), "a valid date read as invalid");
    return ms;
}

int main(void)
{
    const int64_t day = 86400000LL;
    const int64_t d0 = rtc_days_from_civil(2026, 12, 28) * day;

    /* a plain read, to the RTC's 1/256 s */
    s_now_ms = d0 + 12 * 3600000LL + 34 * 60000LL + 56789;
    int64_t t = read_ms();
    CHECK(llabs(t - s_now_ms) < 5, "plain read %lld ms off", (long long)(t - s_now_ms));

    /* the stale date: a read just before midnight, the next one after it. The old read order
     * (SSR, TR, DR, then TR again) left DR locked, so the second read got the old day. */
    s_now_ms = d0 + day - 100;
    t = read_ms();
    CHECK(llabs(t - s_now_ms) < 5, "before midnight %lld ms off", (long long)(t - s_now_ms));
    s_now_ms = d0 + day + 2000;
    t = read_ms();
    CHECK(llabs(t - s_now_ms) < 5, "after midnight %lld ms off (a day is %lld)", (long long)(t - s_now_ms), (long long)day);

    /* any two reads, far apart: each gives its own time */
    for (int k = 0; k < 1000; ++k) {
        s_now_ms = d0 + (int64_t)k * 7777777LL + k;
        t = read_ms();
        if (llabs(t - s_now_ms) >= 5) { CHECK(0, "read %d: %lld ms off", k, (long long)(t - s_now_ms)); break; }
    }

    /* just after a shift, SS above PREDIV_S: the time is before TR's second, not ~194 days after
     * (the old unsigned subtraction) */
    int64_t ms;
    {
        int y; unsigned m, d;
        civil(d0 / day, &y, &m, &d);
        const uint32_t dr = tobcd((unsigned)(y - 2000)) << 16 | tobcd(m) << 8 | tobcd(d);
        CHECK(rtc_cal_to_ms(0x000006u, dr, PREDIV_S + 26u, PREDIV_S, &ms), "after a shift: refused");
        /* TR 00:00:06 and SS 26 counts past PREDIV_S: 6 s - 26/256 s = 5898.4 ms */
        CHECK(llabs(ms - (d0 + 5898)) <= 1, "after a shift %lld ms into the day, want 5898", (long long)(ms - d0));
    }

    /* an invalid month or day (an unset or corrupted calendar) is refused */
    CHECK(!rtc_cal_to_ms(0, 0x260000u, 0, PREDIV_S, &ms), "month 0 accepted");
    CHECK(!rtc_cal_to_ms(0, 0x261301u, 0, PREDIV_S, &ms), "month 13 accepted");
    CHECK(!rtc_cal_to_ms(0, 0x261200u, 0, PREDIV_S, &ms), "day 0 accepted");

    if (!fails) printf("rtc_calc: all passed\n");
    return fails != 0;
}
