/* ft8_timesync.h — discipline utc_clock from the median DT of FT8/FT4 decodes.
 * DT > 0: signals arrive late on our time scale => our clock is AHEAD => retard.
 * Feed every decode's DT for one slot, then ts_end_slot(). */
#ifndef FT8_TIMESYNC_H
#define FT8_TIMESYNC_H
#include <stdint.h>
#include <stdbool.h>

typedef enum { TS_UNSYNCED, TS_ACQUIRING, TS_LOCKED } ts_state_t;

#define TS_MIN_DECODES  3      /* decodes for a confident slot: full correction, immediate lock, RTC write */
#define TS_MIN_ACQ      1      /* fewest decodes that still steer the clock (CRC-checked): half the correction */
#define TS_MAX_STEP_MS  700    /* largest correction queued per slot (10 % slew: 7 s, inside a 15 s slot) */
#define TS_LOCK_MS      100    /* |median| below this => locked */
#define TS_DEADBAND_MS  20     /* don't chase noise */
#define TS_GOOD_SLOTS   2      /* thin slots (1-2 decodes) in a row inside TS_LOCK_MS => locked */
#define TS_SINGLE_MS    300    /* a slot with one decode steers only beyond this: one station's DT also
                                * carries that station's own clock error (bench: +-0.2 s wobble) */
#define TS_SINGLE_LOCKED_MS 500 /* ... and once LOCKED, only beyond this (soak 2026-12-28, 20 m: the only
                                * station heard, 340 ms out on its own clock, moved a locked clock) */
#define TS_PAIR_SPREAD_MS 200  /* a slot with two decodes further apart than this does not steer
                                * (soak 2026-12-28, 40 m: one station 0.8 s fast beside ones on time) */

void       ts_init(void);
ts_state_t ts_state(void);
void       ts_add_dt(float dt_s);
/* Returns the correction queued (ms, + = clock advanced), 0 if none. */
int32_t    ts_end_slot(void);
#endif
