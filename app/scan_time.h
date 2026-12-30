/* scan_time.h: the monitor scan's sweep timer. Portable (host-tested in host/test_scan_time.c).
 *
 * The sweep time is shown on the monitor ("sweep 2.3 s") and sets how long one look stands for
 * in the monitor (sigmon_set_look), which scales its pending, live and evict times. A sweep that
 * a LISTEN paused part way took the pause into its time: on the radio (2026-12-30, 1-15 MHz,
 * three LISTEN/RESUME taps) one sweep came out at 7466 ms against 2340 ms for the others, and
 * for the next sweep the monitor kept rows live about three times too long. So a pause drops
 * the sweep it fell in from the timing: the next whole sweep is timed afresh. */
#ifndef SCAN_TIME_H
#define SCAN_TIME_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t t0;                 /* when the sweep being timed began (0: not timing one) */
    uint32_t ms;                 /* the last whole sweep's time (0: none yet) */
    uint32_t sweeps;             /* sweeps finished */
} scan_time_t;

/* a new scan: no time yet */
static inline void scan_time_reset(scan_time_t *t) { t->t0 = 0; t->ms = 0; t->sweeps = 0; }

/* the scan paused (LISTEN): the sweep under way is not timed; the last time is kept */
static inline void scan_time_pause(scan_time_t *t) { t->t0 = 0; }

/* a sweep ended at now (not 0); true when it was timed whole, its time then in t->ms */
static inline bool scan_time_sweep_end(scan_time_t *t, uint32_t now)
{
    const bool timed = t->t0 != 0;
    if (timed) t->ms = now - t->t0;
    t->t0 = now;
    t->sweeps++;
    return timed;
}
#endif
