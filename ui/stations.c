/* stations.c — see stations.h */
#include "stations.h"

#ifndef COOEE_STATIONS
#define COOEE_STATIONS 1
#endif
#if !COOEE_STATIONS
/* built without the schedule (COOEE_STATIONS=0: ui/stations_gen.c left out, as the retired NN=1 did): an
 * empty one, so no names show; never out of date */
const stn_entry_t stn_entries[1];
const int stn_count = 0;
const char *const stn_names[1] = { "" }, *const stn_short[1] = { "" }, *const stn_lang[1] = { "" },
                  *const stn_itu[1] = { "" }, *const stn_target[1] = { "" };
const uint16_t stn_dates[1][2];
const char stn_season[] = "";
const int32_t stn_ends_day = 0x7fffffff;
#endif

/* days since 1970-01-01 of 1 January of year y, and the year of a day count (Howard
 * Hinnant's days_from_civil / civil_from_days) */
static int64_t jan1(int y)
{
    y -= 1;                                              /* January: counted in the year before's era */
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + 306;   /* 1 Jan = day 306 of the March year */
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}
static int day_of_year(int64_t day)                      /* 1 .. 366 */
{
    int y = (int)(day / 365.2425) + 1970;
    while (jan1(y) > day) --y;
    while (jan1(y + 1) <= day) ++y;
    return (int)(day - jan1(y)) + 1;
}

bool stn_on_air(const stn_entry_t *e, int64_t utc_ms)
{
    if (utc_ms <= 0) return false;
    const int64_t day = utc_ms / 86400000;
    const int min = (int)(utc_ms / 60000 % 1440);
    const int t0 = (int)(e->w1 & 0x7ffu), t1 = (int)(e->w1 >> 11 & 0x7ffu);
    const unsigned mask = e->w1 >> 22 & 0x7fu;
    int d = (int)((day + 3) % 7);                        /* 1970-01-01 was a Thursday: 0 = Monday */
    bool in;
    if (t0 < t1) in = min >= t0 && min < t1;
    else if (t0 > t1) {                                  /* over midnight: the days are the start's */
        in = min >= t0 || min < t1;
        if (in && min < t1) d = (d + 6) % 7;
    } else in = true;                                    /* 0000-0000: all day */
    if (!in || (mask && !(mask >> d & 1u))) return false;
    if (e->w1 >> 29 & 1u) {                              /* part of the season: day of the year */
        const uint16_t *r = stn_dates[e->w2 >> 23];
        const int doy = day_of_year(day);
        if (r[0] <= r[1]) { if (doy < r[0] || doy > r[1]) return false; }
        else if (doy < r[0] && doy > r[1]) return false;  /* over the new year */
    }
    return true;
}

int stn_lower_bound(uint32_t hz)
{
    int lo = 0, hi = stn_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (stn_hz(&stn_entries[mid]) < hz) lo = mid + 1; else hi = mid;
    }
    return lo;
}

int stn_find(uint32_t lo_hz, uint32_t hi_hz, int64_t utc_ms, int *out, int max)
{
    int n = 0;
    for (int i = stn_lower_bound(lo_hz); i < stn_count && n < max && stn_hz(&stn_entries[i]) <= hi_hz; ++i)
        if (stn_on_air(&stn_entries[i], utc_ms)) out[n++] = i;
    return n;
}

uint32_t stn_next(uint32_t hz, int dir, int64_t utc_ms)
{
    if (dir > 0) {
        for (int i = stn_lower_bound(hz + 501); i < stn_count; ++i)
            if (stn_on_air(&stn_entries[i], utc_ms)) return stn_hz(&stn_entries[i]);
    } else {
        for (int i = stn_lower_bound(hz > 500 ? hz - 500 : 0) - 1; i >= 0; --i)
            if (stn_on_air(&stn_entries[i], utc_ms)) return stn_hz(&stn_entries[i]);
    }
    return 0;
}

bool stn_old(int64_t utc_ms) { return utc_ms / 86400000 > stn_ends_day; }
