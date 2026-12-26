/* rtc_drift.c — see rtc_drift.h */
#include "rtc_drift.h"

void rtc_drift_restart(rtc_drift_t *d) { d->anchored = false; }

double rtc_drift_hours(const rtc_drift_t *d, uint32_t ms)
{
    return d->anchored ? (double)(uint32_t)(ms - d->a_ms) / 3.6e6 : 0.0;
}

bool rtc_drift_feed(rtc_drift_t *d, uint32_t ms, int64_t rtc_ms, int64_t steps, double *ppm)
{
    if (!d->anchored) {
        d->anchored = true; d->a_ms = ms; d->a_rtc = rtc_ms; d->a_steps = steps;
        return false;
    }
    const uint32_t el = ms - d->a_ms;                     /* wraps after 49 days: fine */
    const double rtc_el = (double)(rtc_ms - d->a_rtc - (steps - d->a_steps));
    const double p = (rtc_el - el) / (double)(el ? el : 1) * 1e6;
    if (el > 60000u && (p > 500.0 || p < -500.0)) {       /* nonsense: start again */
        d->a_ms = ms; d->a_rtc = rtc_ms; d->a_steps = steps;
        return false;
    }
    if (el < RTC_DRIFT_WINDOW_MS) return false;
    *ppm = p;
    d->a_ms = ms; d->a_rtc = rtc_ms; d->a_steps = steps;
    return true;
}
