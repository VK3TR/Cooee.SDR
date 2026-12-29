/* stations.c — see stations.h */
#include "stations.h"

#ifndef COOEE_STATIONS
#define COOEE_STATIONS 1
#endif
#if !COOEE_STATIONS
/* built without the schedule (COOEE_STATIONS=0: ui/stations_gen.c left out, as the retired NN=1 did): an
 * empty one, so no names show; never out of date */
const int stn_count = 0, stn_nfq = 0;
const uint32_t stn_fq_hz[1], stn_ent[1], stn_prog[1], stn_time[1], stn_check;
const uint16_t stn_fq_first[1], stn_name_off[1], stn_short_off[1], stn_lang_off[1], stn_itu_off[1], stn_target_off[1];
const uint8_t stn_short_len[1];
const char stn_text[1], stn_text_lang[1], stn_text_itu[1], stn_text_target[1];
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

/* the frequency row that entry i is in: the last f with stn_fq_first[f] <= i */
static int fq_of(int i)
{
    int lo = 0, hi = stn_nfq - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (stn_fq_first[mid] <= i) lo = mid; else hi = mid - 1;
    }
    return lo;
}

uint32_t stn_hz(int i) { return stn_fq_hz[fq_of(i)] * 100u; }

bool stn_on_air(int i, int64_t utc_ms)
{
    const uint32_t w = stn_ent[i];
    return stn_slot_on_air(stn_time[w >> 11 & 0x7ffu], w >> 22 & 0x7fu, utc_ms);
}

bool stn_slot_on_air(uint32_t tm, unsigned dr, int64_t utc_ms)
{
    if (utc_ms <= 0) return false;
    const int64_t day = utc_ms / 86400000;
    const int min = (int)(utc_ms / 60000 % 1440);
    const int t0 = (int)(tm & 0x7ffu), t1 = (int)(tm >> 11 & 0x7ffu);
    const unsigned mask = tm >> 22 & 0x7fu;
    int d = (int)((day + 3) % 7);                        /* 1970-01-01 was a Thursday: 0 = Monday */
    bool in;
    if (t0 < t1) in = min >= t0 && min < t1;
    else if (t0 > t1) {                                  /* over midnight: the days are the start's */
        in = min >= t0 || min < t1;
        if (in && min < t1) d = (d + 6) % 7;
    } else in = true;                                    /* 0000-0000: all day */
    if (!in || (mask && !(mask >> d & 1u))) return false;
    if (dr) {                                            /* part of the season: day of the year */
        const uint16_t *r = stn_dates[dr - 1];
        const int doy = day_of_year(day);
        if (r[0] <= r[1]) { if (doy < r[0] || doy > r[1]) return false; }
        else if (doy < r[0] && doy > r[1]) return false;  /* over the new year */
    }
    return true;
}

/* the first frequency row at or above hz (stn_nfq if none) */
static int fq_lower_bound(uint32_t hz)
{
    int lo = 0, hi = stn_nfq;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (stn_fq_hz[mid] * 100u < hz) lo = mid + 1; else hi = mid;
    }
    return lo;
}

int stn_lower_bound(uint32_t hz)
{
    const int f = fq_lower_bound(hz);
    return f < stn_nfq ? stn_fq_first[f] : stn_count;
}

int stn_find(uint32_t lo_hz, uint32_t hi_hz, int64_t utc_ms, int *out, int max)
{
    int n = 0;
    for (int f = fq_lower_bound(lo_hz); f < stn_nfq && n < max && stn_fq_hz[f] * 100u <= hi_hz; ++f)
        for (int i = stn_fq_first[f]; i < stn_fq_first[f + 1] && n < max; ++i)
            if (stn_on_air(i, utc_ms)) out[n++] = i;
    return n;
}

/* a station on the air at frequency row f */
static bool fq_on_air(int f, int64_t utc_ms)
{
    for (int i = stn_fq_first[f]; i < stn_fq_first[f + 1]; ++i) if (stn_on_air(i, utc_ms)) return true;
    return false;
}

uint32_t stn_next(uint32_t hz, int dir, int64_t utc_ms)
{
    if (dir > 0) {
        for (int f = fq_lower_bound(hz + 501); f < stn_nfq; ++f)
            if (fq_on_air(f, utc_ms)) return stn_fq_hz[f] * 100u;
    } else {
        for (int f = fq_lower_bound(hz > 500 ? hz - 500 : 0) - 1; f >= 0; --f)
            if (fq_on_air(f, utc_ms)) return stn_fq_hz[f] * 100u;
    }
    return 0;
}

bool stn_old(int64_t utc_ms) { return utc_ms / 86400000 > stn_ends_day; }
