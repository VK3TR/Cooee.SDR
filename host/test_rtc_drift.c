/* test_rtc_drift.c — the RTC drift measurement: an RTC running 23.4 ppm fast with 3.9 ms
 * steps, read every minute, the firmware stepping it now and then; then trimmed. */
#include "rtc_drift.h"
#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main(void)
{
    rtc_drift_t d = { 0 };
    double rate = 23.4e-6, rtc = 1798250000000.0, steps = 0, ppm = 0;
    uint32_t ms = 4000000000u;                            /* wraps during the run */
    int got = 0;
    for (int min = 0; min < 5 * 60; ++min) {
        if (min == 37) { rtc -= 812; steps -= 812; }      /* the FT8 sync writes the RTC back */
        if (min == 150) { rtc += 41; steps += 41; }
        double q = floor(rtc / 3.90625) * 3.90625;        /* what a read sees */
        if (rtc_drift_feed(&d, ms, (int64_t)q, (int64_t)steps, &ppm)) {
            ++got;
            if (got == 1) {
                CHECK(fabs(ppm - 23.4) < 0.6, "first window: %.2f ppm, want 23.4", ppm);
                rate -= ppm * 1e-6;                       /* trimmed by what it measured */
            } else CHECK(fabs(ppm) < 0.6, "after the trim: %.2f ppm, want 0", ppm);
        }
        ms += 60000u; rtc += 60000.0 * (1 + rate);
    }
    CHECK(got == 2, "two 2 h windows in 5 h (%d)", got);
    /* nonsense: the RTC jumps a day without a write: start again, no report */
    rtc_drift_restart(&d);
    CHECK(!rtc_drift_feed(&d, ms, (int64_t)rtc, (int64_t)steps, &ppm), "first feed anchors");
    rtc += 86400000.0;
    ms += 120000u;
    CHECK(!rtc_drift_feed(&d, ms, (int64_t)rtc, (int64_t)steps, &ppm) && rtc_drift_hours(&d, ms) < 0.01, "a jump starts the window again");
    printf(fails ? "rtc_drift: FAILED\n" : "rtc_drift: OK\n");
    return fails != 0;
}
