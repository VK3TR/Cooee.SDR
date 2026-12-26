/* test_wwv.c — the WWV/WWVH decoder on synthetic I/Q: the NIST frame (SP 432 table 3.13)
 * on a 100 Hz subcarrier (30 ms suppressed at each second, high for 170/470/770 ms, then
 * 15 dB down), 5 ms ticks, a 500 Hz tone, the carrier a little off the dial, noise, fading.
 * Our clock runs a known amount ahead; the decoder must find the time and that offset. */
#include "wwv_rx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

#define FS 32000
static uint32_t rng = 777;
static float gauss(void)
{
    float u, v, s;
    do {
        rng = rng * 1664525u + 1013904223u; u = (rng >> 8) / 8388608.0f - 1.0f;
        rng = rng * 1664525u + 1013904223u; v = (rng >> 8) / 8388608.0f - 1.0f;
        s = u * u + v * v;
    } while (s >= 1 || s == 0);
    return u * sqrtf(-2 * logf(s) / s);
}

static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

/* the frame for the minute starting at utc_ms: 'H' hole, 'P' marker, '0' / '1' */
static void frame(int64_t utc_ms, char f[60], int dut1_ds)
{
    int64_t s = utc_ms / 1000, day = s / 86400;
    int tod = (int)(s % 86400), hh = tod / 3600, mm = tod / 60 % 60;
    /* year and day of year from the day count */
    int y = 1970; while (days_from_civil(y + 1, 1, 1) <= day) ++y;
    int doy = (int)(day - days_from_civil(y, 1, 1)) + 1, yy = y % 100;
    memset(f, '0', 60);
    f[0] = 'H';
    for (int p = 9; p <= 59; p += 10) f[p] = 'P';
    #define PUT(sec, v, w) do { if ((v) & (w)) f[sec] = '1'; } while (0)
    for (int k = 0; k < 4; ++k) { PUT(4 + k, yy % 10, 1 << k); PUT(51 + k, yy / 10, 1 << k); }
    for (int k = 0; k < 4; ++k) { PUT(10 + k, mm % 10, 1 << k); PUT(20 + k, hh % 10, 1 << k); PUT(30 + k, doy % 10, 1 << k); PUT(35 + k, doy / 10 % 10, 1 << k); }
    for (int k = 0; k < 3; ++k) { PUT(15 + k, mm / 10, 1 << k); PUT(56 + k, abs(dut1_ds), 1 << k); }
    for (int k = 0; k < 2; ++k) { PUT(25 + k, hh / 10, 1 << k); PUT(40 + k, doy / 100, 1 << k); }
    if (dut1_ds > 0) f[50] = '1';
}

typedef struct { int n; wwv_time_t last; } got_t;
static void on_time(const wwv_time_t *t, void *ctx) { got_t *g = ctx; g->n++; g->last = *t; }
static int verbose;
static void on_text(const char *line, const char *key, void *ctx) { (void)ctx; if (verbose > 1 || (verbose && !key)) printf("  %s\n", line); }

/* run `secs` seconds starting at true UTC t0 (ms); our clock = true + ahead_ms. cnr_db: carrier
 * power over the noise in +-300 Hz; fade: fading depth (0 none, 0.7 = down to 30 %) */
static int burst_sec = -1;              /* this second of the run: a strong 100 Hz burst early in it */
static double amp = 6000.0;             /* the carrier's level (int16 samples) */
static got_t run(int64_t t0, double ahead_ms, int secs, float cnr_db, float fade, float f_off, int signal)
{
    static wwv_rx_t r;
    got_t g = { 0 };
    wwv_rx_init(&r, on_time, on_text, &g);
    const float nsd = sqrtf(powf(10.0f, -cnr_db / 10.0f) * FS / 600.0f / 2.0f);   /* per component */
    enum { BLK = 512 };
    static int16_t iq[2 * BLK];
    char f[60]; int64_t fmin = -1;
    double ph = 0;
    for (int64_t k = 0; k < (int64_t)secs * FS; k += BLK) {
        for (int j = 0; j < BLK; ++j) {
            const double t = t0 + (double)(k + j) * 1000.0 / FS;      /* true ms */
            const int64_t ms = (int64_t)floor(t), minute = ms - ms % 60000;
            if (minute != fmin) { frame(minute, f, 3); fmin = minute; }
            const int sec = (int)(ms % 60000 / 1000), rel = (int)(ms % 1000);
            const double ts = (t - (ms - rel)) / 1000.0;              /* seconds into this second */
            const char c = f[sec];
            const int hi_end = c == 'H' ? 0 : c == 'P' ? 800 : c == '1' ? 500 : 200;
            double sub = rel < 30 ? 0 : rel < hi_end ? 1.0 : 0.178;
            double env = 1.0 + 0.5 * sub * sin(2 * M_PI * 100 * ts);
            if (rel < 5 && sec != 29 && sec != 59) env += 0.9 * sin(2 * M_PI * 1000 * ts);   /* the tick */
            else if (rel >= 40) env += 0.25 * sin(2 * M_PI * 500 * ts);                     /* a 500 Hz tone */
            if ((k + j) / FS == burst_sec && rel >= 40 && rel < 200) env += 40.0 * sin(2 * M_PI * 100 * ts);
            if (fade > 0) env *= 1.0 - fade * 0.5 * (1 + sin(2 * M_PI * t / 7300.0));
            ph += 2 * M_PI * f_off / FS;
            double a = signal ? amp * env : 0;
            iq[2 * j] = (int16_t)lrint(a * cos(ph) + amp * nsd * gauss());
            iq[2 * j + 1] = (int16_t)lrint(a * sin(ph) + amp * nsd * gauss());
        }
        wwv_rx_push(&r, iq, BLK, t0 + (double)k * 1000.0 / FS + ahead_ms);
    }
    return g;
}

int main(int argc, char **argv)
{
    verbose = argc > 1 ? atoi(argv[1]) : 0;
    const int64_t T = (days_from_civil(2026, 12, 26) * 86400LL + 4 * 3600 + 13 * 60 + 37) * 1000LL;   /* 2026-12-26 04:13:37 */
    /* clean, the clock 1234.5 ms ahead, the carrier 40 Hz off: the time and the offset */
    got_t g = run(T, 1234.5, 4 * 60, 30, 0, 40, 1);
    CHECK(g.n >= 1, "clean: a time reported (%d)", g.n);
    if (g.n) {
        int64_t want = g.last.utc_ms;
        CHECK(want % 60000 == 0 && want >= T && want <= T + 240000, "clean: on a minute in the run");
        CHECK(g.last.year == 2026 && g.last.doy == 360 && g.last.dut1_ds == 3, "clean: 2026 day 360 DUT1 +0.3 (%d %d %d)", g.last.year, g.last.doy, g.last.dut1_ds);
        double err = g.last.offset_ms - 1234.5;
        printf("wwv: clean offset error %+.1f ms (delay constant %.1f)\n", err, WWV_DELAY_MS);
        CHECK(fabs(err) <= 3.0, "clean: offset %lld, want 1234.5 +-3", (long long)g.last.offset_ms);
    }
    /* our clock behind by 7.3 s and a minute off in the hour digits: still found */
    g = run(T + 3600000 * 7 + 17000, -7300, 4 * 60, 30, 0, -60, 1);
    CHECK(g.n >= 1 && llabs(g.last.offset_ms + 7300) <= 3, "behind 7.3 s: offset %lld (n %d)", (long long)g.last.offset_ms, g.n);
    if (g.n) CHECK(g.last.hour == 11, "hour 11 (%d)", g.last.hour);
    /* weaker, and fading: 15 dB in +-300 Hz (5 dB in a 6 kHz AM channel); 20 dB fading to
     * half every 7.3 s. (One frame at a time: about 12 dB is the limit without fading.) */
    g = run(T, 250, 8 * 60, 15, 0, 20, 1);
    CHECK(g.n >= 2 && llabs(g.last.offset_ms - 250) <= 3, "15 dB: offset %lld (n %d)", (long long)g.last.offset_ms, g.n);
    g = run(T, 250, 8 * 60, 20, 0.5f, 20, 1);
    CHECK(g.n >= 2 && llabs(g.last.offset_ms - 250) <= 3, "20 dB fading: offset %lld (n %d)", (long long)g.last.offset_ms, g.n);
    /* a strong burst of 100 Hz early in one second (interference, a crash): decoding goes on */
    burst_sec = 12; amp = 600.0;             /* room for the burst under int16 */
    g = run(T, 250, 5 * 60, 25, 0, 20, 1);
    burst_sec = -1; amp = 6000.0;
    CHECK(g.n >= 2 && llabs(g.last.offset_ms - 250) <= 3, "after a burst: offset %lld (n %d)", (long long)g.last.offset_ms, g.n);
    /* noise only, 10 minutes: never a time */
    g = run(T, 0, 10 * 60, 0, 0, 0, 0);
    CHECK(g.n == 0, "noise only: no time (%d)", g.n);
    printf(fails ? "wwv: FAILED\n" : "wwv: OK\n");
    return fails != 0;
}
