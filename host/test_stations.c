/* test_stations.c — the schedule lookup (ui/stations.c): the time rules on entries made
 * here, then stn_find / stn_next against a plain search of the packed table (any season). */
#include "stations.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static stn_entry_t mk(int t0, int t1, unsigned mask, int dated, unsigned di)
{
    stn_entry_t e = { 95800u, (uint32_t)t0 | (uint32_t)t1 << 11 | mask << 22 | (uint32_t)dated << 29, di << 23 };
    return e;
}

/* ms of a UTC time: 2026-12-28 is a Monday (day 20815) */
static int64_t at(int day, int h, int m) { return ((int64_t)day * 1440 + h * 60 + m) * 60000; }
#define MON 20815

int main(void)
{
    stn_entry_t e = mk(18 * 60, 20 * 60, 0, 0, 0);                    /* 1800-2000 daily */
    CHECK(stn_on_air(&e, at(MON, 18, 0)) && stn_on_air(&e, at(MON, 19, 59)), "1800-2000 on air at 1800 and 1959");
    CHECK(!stn_on_air(&e, at(MON, 20, 0)) && !stn_on_air(&e, at(MON, 17, 59)), "1800-2000 off at 2000 and 1759");
    CHECK(!stn_on_air(&e, 0), "no clock: nothing on the air");
    e = mk(22 * 60, 2 * 60, 1u << 4, 0, 0);                          /* 2200-0200, Fridays */
    CHECK(stn_on_air(&e, at(MON + 4, 23, 0)), "Friday 2300");
    CHECK(stn_on_air(&e, at(MON + 5, 1, 0)), "Saturday 0100 is Friday's programme");
    CHECK(!stn_on_air(&e, at(MON + 4, 1, 0)), "Friday 0100 is Thursday's");
    CHECK(!stn_on_air(&e, at(MON + 5, 23, 0)), "Saturday 2300");
    e = mk(0, 1440, 0, 0, 0);
    CHECK(stn_on_air(&e, at(MON, 0, 0)) && stn_on_air(&e, at(MON, 23, 59)), "0000-2400");
    e = mk(0, 0, (1u << 5) | (1u << 6), 0, 0);                         /* 0000-0000, weekends */
    CHECK(stn_on_air(&e, at(MON + 6, 12, 0)) && !stn_on_air(&e, at(MON, 12, 0)), "all day, weekends only");
    /* dates: the table's own date ranges */
    for (unsigned di = 0; di < 3; ++di) {
        const uint16_t a = stn_dates[di][0], b = stn_dates[di][1];
        if (!a) break;
        e = mk(0, 1440, 0, 1, di);
        /* 2027: day of the year d is day 20819 + d (1 January 2027 = day 20819) */
        CHECK(stn_on_air(&e, at(20818 + a, 12, 0)), "dates %u-%u: on the first day", a, b);
        if (a <= b && a > 1) CHECK(!stn_on_air(&e, at(20818 + a - 1, 12, 0)), "dates %u-%u: off the day before", a, b);
        if (a <= b && b < 365) CHECK(!stn_on_air(&e, at(20818 + b + 1, 12, 0)), "dates %u-%u: off the day after", a, b);
    }

    /* the table: sorted, and the lookups agree with a plain search */
    for (int i = 1; i < stn_count; ++i) CHECK(stn_hz(&stn_entries[i - 1]) <= stn_hz(&stn_entries[i]), "sorted at %d", i);
    CHECK(stn_count > 1000, "the table holds the schedule (%d)", stn_count);
    const int64_t t = at(MON, 19, 30);
    int ix[64];
    int n = stn_find(9400000, 9900000, t, ix, 64), m = 0;
    for (int i = 0; i < stn_count; ++i) {
        uint32_t f = stn_hz(&stn_entries[i]);
        if (f >= 9400000 && f <= 9900000 && stn_on_air(&stn_entries[i], t)) {
            CHECK(m < n && ix[m] == i, "stn_find: entry %d", i);
            ++m;
        }
    }
    CHECK(n > 5 && (n == m || n == 64), "31 m on a Monday evening: %d stations (%d by search)", n, m);
    uint32_t f = 5900000;
    for (int step = 0; step < 50; ++step) {
        uint32_t nx = stn_next(f, 1, t), want = 0;
        for (int i = 0; i < stn_count && !want; ++i)
            if (stn_hz(&stn_entries[i]) > f + 500 && stn_on_air(&stn_entries[i], t)) want = stn_hz(&stn_entries[i]);
        CHECK(nx == want, "stn_next up from %u: %u, want %u", f, nx, want);
        if (!nx) break;
        CHECK(stn_next(nx, -1, t) < nx, "and back down from %u", nx);
        f = nx;
    }
    CHECK(stn_next(30000000, 1, t) == 0 || stn_next(30000000, 1, t) > 30000500, "nothing above the top");
    CHECK(!stn_old(at(stn_ends_day, 12, 0)) && stn_old(at(stn_ends_day + 1, 12, 0)), "the season's end");
    for (int i = 0; i < stn_count; ++i) {
        const char *s = stn_name(&stn_entries[i]);
        for (; *s; ++s) if (*s < 32 || *s > 126) { CHECK(0, "name %d is plain ASCII", i); break; }
    }
    printf(fails ? "stations: FAILED\n" : "stations: OK (%d entries, season %s)\n", stn_count, stn_season);
    return fails != 0;
}
