/* rtc_drift.h — how fast the RTC's 32.768 kHz crystal runs, measured while the radio is on.
 *
 * The clock the radio shows runs from the TCXO while it is on (decoders/utc_clock.c, a few
 * ppm); the RTC runs from its own watch crystal, on the coin cell when the radio is off,
 * and starts the clock at the next boot. A watch crystal is often tens of ppm out: 30 ppm is
 * 2.6 s a day, and FT8 needs the clock right to about a second. While the radio runs, the
 * RTC and the TCXO's millisecond count run side by side, so the RTC's rate can be measured
 * without any time signal: over a window of at least two hours the RTC's 3.9 ms steps
 * (PREDIV_S 255) resolve half a ppm. The steps the firmware writes into the RTC meanwhile
 * (rtc_steps_ms, from the FT8 time sync, WWV, RDS, make settime) are taken off. The caller
 * then trims the RTC (RTC_CALR) by what it measured, and the next window measures what is
 * left. The TCXO's own error (a few ppm) is in the answer too.
 * Portable C99: host-tested in host/test_rtc_drift.c. */
#ifndef RTC_DRIFT_H
#define RTC_DRIFT_H
#include <stdbool.h>
#include <stdint.h>

#define RTC_DRIFT_WINDOW_MS (2u * 3600u * 1000u)

typedef struct {
    bool anchored;
    uint32_t a_ms;          /* the TCXO's ms count at the window's start */
    int64_t a_rtc;          /* the RTC then (ms) */
    int64_t a_steps;        /* rtc_steps_ms() then */
} rtc_drift_t;

/* Feed every minute or so: ms = the TCXO's ms count (board_millis), rtc_ms = the RTC's time,
 * steps = rtc_steps_ms(). Returns true when a window ends, with *ppm = how fast the RTC ran
 * over it (+ = fast); the next window starts there. A reading that makes no sense (over
 * 500 ppm: the RTC stopped or jumped) starts the window again. */
bool rtc_drift_feed(rtc_drift_t *d, uint32_t ms, int64_t rtc_ms, int64_t steps, double *ppm);
/* start the next window at the next feed (after the trim changed) */
void rtc_drift_restart(rtc_drift_t *d);
/* hours into the current window (0 when none) */
double rtc_drift_hours(const rtc_drift_t *d, uint32_t ms);
#endif
