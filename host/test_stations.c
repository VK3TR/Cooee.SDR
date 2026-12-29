/* test_stations.c — the schedule lookup (ui/stations.c): the time rules on entries made
 * here, then stn_find / stn_next against a plain search of the packed table (any season). */
#include "stations.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

typedef struct { uint32_t tm; unsigned dr; } slot_t;
static slot_t mk(int t0, int t1, unsigned mask, int dated, unsigned di)
{
    slot_t e = { (uint32_t)t0 | (uint32_t)t1 << 11 | mask << 22, dated ? di + 1 : 0 };
    return e;
}
#define ON(e, t) stn_slot_on_air((e).tm, (e).dr, (t))

/* FNV-1a, as tools/eibi_pack.py computes stn_check */
static uint32_t h;
static void fb(const void *p, size_t n) { const uint8_t *b = p; for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x01000193u; }

/* ms of a UTC time: 2026-12-28 is a Monday (day 20815) */
static int64_t at(int day, int h, int m) { return ((int64_t)day * 1440 + h * 60 + m) * 60000; }
#define MON 20815

int main(void)
{
    slot_t e = mk(18 * 60, 20 * 60, 0, 0, 0);                    /* 1800-2000 daily */
    CHECK(ON(e, at(MON, 18, 0)) && ON(e, at(MON, 19, 59)), "1800-2000 on air at 1800 and 1959");
    CHECK(!ON(e, at(MON, 20, 0)) && !ON(e, at(MON, 17, 59)), "1800-2000 off at 2000 and 1759");
    CHECK(!ON(e, 0), "no clock: nothing on the air");
    e = mk(22 * 60, 2 * 60, 1u << 4, 0, 0);                          /* 2200-0200, Fridays */
    CHECK(ON(e, at(MON + 4, 23, 0)), "Friday 2300");
    CHECK(ON(e, at(MON + 5, 1, 0)), "Saturday 0100 is Friday's programme");
    CHECK(!ON(e, at(MON + 4, 1, 0)), "Friday 0100 is Thursday's");
    CHECK(!ON(e, at(MON + 5, 23, 0)), "Saturday 2300");
    e = mk(0, 1440, 0, 0, 0);
    CHECK(ON(e, at(MON, 0, 0)) && ON(e, at(MON, 23, 59)), "0000-2400");
    e = mk(0, 0, (1u << 5) | (1u << 6), 0, 0);                         /* 0000-0000, weekends */
    CHECK(ON(e, at(MON + 6, 12, 0)) && !ON(e, at(MON, 12, 0)), "all day, weekends only");
    /* dates: the table's own date ranges */
    for (unsigned di = 0; di < 3; ++di) {
        const uint16_t a = stn_dates[di][0], b = stn_dates[di][1];
        if (!a) break;
        e = mk(0, 1440, 0, 1, di);
        /* 2027: day of the year d is day 20819 + d (1 January 2027 = day 20819) */
        CHECK(ON(e, at(20818 + a, 12, 0)), "dates %u-%u: on the first day", a, b);
        if (a <= b && a > 1) CHECK(!ON(e, at(20818 + a - 1, 12, 0)), "dates %u-%u: off the day before", a, b);
        if (a <= b && b < 365) CHECK(!ON(e, at(20818 + b + 1, 12, 0)), "dates %u-%u: off the day after", a, b);
    }

    /* the table: sorted, and the lookups agree with a plain search */
    for (int i = 1; i < stn_count; ++i) CHECK(stn_hz(i - 1) <= stn_hz(i), "sorted at %d", i);
    CHECK(stn_count > 1000, "the table holds the schedule (%d)", stn_count);
    const int64_t t = at(MON, 19, 30);
    int ix[64];
    int n = stn_find(9400000, 9900000, t, ix, 64), m = 0;
    for (int i = 0; i < stn_count; ++i) {
        uint32_t f = stn_hz(i);
        if (f >= 9400000 && f <= 9900000 && stn_on_air(i, t)) {
            CHECK(m < n && ix[m] == i, "stn_find: entry %d", i);
            ++m;
        }
    }
    CHECK(n > 5 && (n == m || n == 64), "31 m on a Monday evening: %d stations (%d by search)", n, m);
    uint32_t f = 5900000;
    for (int step = 0; step < 50; ++step) {
        uint32_t nx = stn_next(f, 1, t), want = 0;
        for (int i = 0; i < stn_count && !want; ++i)
            if (stn_hz(i) > f + 500 && stn_on_air(i, t)) want = stn_hz(i);
        CHECK(nx == want, "stn_next up from %u: %u, want %u", f, nx, want);
        if (!nx) break;
        CHECK(stn_next(nx, -1, t) < nx, "and back down from %u", nx);
        f = nx;
    }
    CHECK(stn_next(30000000, 1, t) == 0 || stn_next(30000000, 1, t) > 30000500, "nothing above the top");
    CHECK(!stn_old(at(stn_ends_day, 12, 0)) && stn_old(at(stn_ends_day + 1, 12, 0)), "the season's end");
    for (int i = 0; i < stn_count; ++i) {
        const char *s = stn_name(i);
        for (; *s; ++s) if (*s < 32 || *s > 126) { CHECK(0, "name %d is plain ASCII", i); break; }
    }
    /* every entry decodes to what the packer read from the schedule: frequency, times, days,
     * dates, name, label, language, country and target (the packer's checksum over its input) */
    h = 0x811c9dc5;
    for (int i = 0; i < stn_count; ++i) {
        const uint32_t w = stn_ent[i], tm = stn_time[w >> 11 & 0x7ffu], dr = w >> 22 & 0x7fu;
        const uint32_t f = stn_hz(i) / 100u;
        const uint16_t t0 = tm & 0x7ffu, t1 = tm >> 11 & 0x7ffu, a = dr ? stn_dates[dr - 1][0] : 0, b = dr ? stn_dates[dr - 1][1] : 0;
        const uint8_t mask = tm >> 22 & 0x7fu;
        fb(&f, 4); fb(&t0, 2); fb(&t1, 2); fb(&mask, 1); fb(&a, 2); fb(&b, 2);
        const char *lb; const int ln = stn_label(i, &lb);
        fb(stn_name(i), strlen(stn_name(i)) + 1); fb(lb, (size_t)ln); fb("", 1);
        fb(stn_language(i), strlen(stn_language(i)) + 1); fb(stn_country(i), strlen(stn_country(i)) + 1);
        fb(stn_to(i), strlen(stn_to(i)) + 1);
        CHECK(ln > 0 && ln <= 14 && memchr(lb, 0, (size_t)ln) == NULL, "label %d: 1..14 characters (%d)", i, ln);
    }
    CHECK(h == stn_check, "the tables decode to the schedule the packer read (0x%08x, want 0x%08x)", h, stn_check);
    printf(fails ? "stations: FAILED\n" : "stations: OK (%d entries, season %s)\n", stn_count, stn_season);
    return fails != 0;
}
