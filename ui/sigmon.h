/* sigmon.h — signal monitor: which signals the panorama has shown, how strong, how
 * wide, how often and when last.
 *
 * The application gives it each panorama frame (dBm per column, as the spectrum shows it)
 * with the frame's frequency scale. Each frame:
 *   - the noise floor is the 30th percentile of the columns (smoothed; taken afresh when
 *     the scale changes, e.g. another zoom);
 *   - a signal is a group of columns at least SIGMON_EDGE_DB over the floor (one quieter
 *     column inside it is bridged) whose strongest column is at least the threshold over
 *     the floor (default SIGMON_THR_DB). Its frequency is the peak, refined to a fraction
 *     of a column with a parabola; its edges give its bandwidth (CW, SSB, AM look different);
 *   - each signal goes to the entry it overlaps, or a new one. A new entry shows only after
 *     SIGMON_CONFIRM frames within SIGMON_PEND_MS, each within about a column of it (a noise
 *     peak seldom comes back at the same place), and is dropped unseen if it does not.
 * Entries are in absolute Hz, so they stay when the radio is retuned; one outside the
 * frame's span is left alone. States, from the time since last heard and the share of
 * recent frames it was in (duty, ~1.6 s memory at 10 frames/s):
 *   LIVE  heard within SIGMON_LIVE_MS and in at least half the recent frames (steady);
 *   BURST heard within SIGMON_BURST_MS otherwise (comes and goes, or just stopped);
 *   HEARD heard earlier.
 * Pinned entries are never evicted and survive sigmon_clear(). With the table full, a new
 * signal replaces the entry heard longest ago that is not live, pinned or heard in the last
 * 0.5 s, else it is dropped (counted: evicted, dropped).
 * Columns at SPEC_NO_DATA_DB and within +-max(1 kHz, 1.5 columns) of the tuner LO (its DC
 * offset) do not count. Pure C, no allocation: the caller owns the sigmon_t (1.5 KB);
 * sigmon_push takes about 1.5 KB of stack. */
#ifndef SIGMON_H
#define SIGMON_H
#include <stdint.h>
#include <stdbool.h>

#define SIGMON_N        40       /* entries kept */
#define SIGMON_COLS_MAX 400      /* columns per frame, at most (SPEC_COLS 380) */
#define SIGMON_THR_DB   10.0f    /* default threshold over the floor, and the lowest the screen
                                  * offers: each column is the strongest of ~5 FFT bins, and at 8 dB
                                  * a noise peak still showed once in 300 s (host test) */
#define SIGMON_EDGE_DB  5.0f     /* a signal's extent: columns this far over the floor */
#define SIGMON_CONFIRM  3        /* frames before a new entry shows */
#define SIGMON_PEND_MS  2000     /* a new entry not confirmed within this of its first frame is dropped */
#define SIGMON_LIVE_MS  1500
#define SIGMON_BURST_MS 10000
#define SIGMON_DET_MAX  48       /* signals taken from one frame: the strongest */
#define SIGMON_MATCH_HZ 300      /* a signal within this of an entry's edges is that entry (at least a column) */
#define SIGMON_SB_HZ    4500     /* AM: a sideband's reach from its carrier (broadcast audio to 4.5 kHz;
                                  * the next channel is 5 kHz away on HF, 9 or 10 kHz on MW) */
#define SIGMON_SB_DB    6.0f     /* AM: a sideband is at least this under its carrier (overnight on HF,
                                  * the split-off sideband rows were 17-23 dB under) */

enum { SIGMON_USED = 1, SIGMON_PIN = 2 };
typedef struct {
    uint32_t hz;                 /* peak frequency */
    uint32_t lo_hz, hi_hz;       /* edges (SIGMON_EDGE_DB over the floor) */
    uint32_t first_ms, last_ms;  /* first and last heard */
    uint32_t on_ms;              /* time heard in all */
    int16_t  snr10, best10;      /* last and strongest peak over the floor, 0.1 dB */
    uint16_t hits;               /* frames heard (stops at 65535) */
    uint8_t  duty;               /* share of recent frames heard, 255 = all */
    uint8_t  flags;              /* SIGMON_USED, SIGMON_PIN */
} sigmon_ent_t;

typedef enum { SM_NONE = 0, SM_PENDING, SM_LIVE, SM_BURST, SM_HEARD } sigmon_state_t;
typedef enum { SM_BY_FREQ = 0, SM_BY_LEVEL, SM_BY_TIME, SM_BY_RECENT, SM_SORTS } sigmon_sort_t;

typedef struct sigmon {
    sigmon_ent_t e[SIGMON_N];
    float    floor_db;           /* noise floor, dBm */
    float    thr_db;             /* threshold over the floor */
    double   hpc;                /* the last frame's Hz per column */
    double   span_lo, span_hi;   /* the last frame's span, Hz */
    uint32_t last_ms;            /* the last frame's time (0: none yet) */
    uint32_t frames, evicted, dropped;
    bool     have_floor;
    bool     am;                 /* the radio is in AM: merge sidebands into their carrier (sigmon_set_am) */
} sigmon_t;

void sigmon_init(sigmon_t *m, float thr_db);
void sigmon_clear(sigmon_t *m);                         /* forget all but the pinned entries */
/* AM (and SAM): a signal within SIGMON_SB_HZ of a LIVE carrier heard in the same frame, and at
 * least SIGMON_SB_DB weaker, is taken as that carrier's sideband: it makes no entry of its own
 * (a pinned entry still takes it). The gap between a carrier and its sideband can fall to the
 * floor, so the edges alone split them (overnight on 49 m: a row 4 kHz off each strong carrier).
 * Off in the other modes: a weak CW or SSB signal next to a strong one is a signal. */
void sigmon_set_am(sigmon_t *m, bool on);
/* one frame: db[0..n-1] in dBm; column c spans centre_hz + (c - n/2) * hz_per_col upwards */
void sigmon_push(sigmon_t *m, const float *db, int n, double centre_hz, double hz_per_col, double lo_hz, uint32_t now_ms);
sigmon_state_t sigmon_state(const sigmon_ent_t *e, uint32_t now_ms);
int  sigmon_count(const sigmon_t *m, uint32_t now_ms, int *live);   /* entries shown (not pending); live: how many LIVE */
/* the entries shown (not pending), pinned first, then by `by`; idx gets up to max entry numbers */
int  sigmon_list(const sigmon_t *m, sigmon_sort_t by, uint32_t now_ms, uint8_t *idx, int max);
void sigmon_pin(sigmon_t *m, int i, bool on);
/* one table line for entry i, SIGMON_LINE characters:
 *   pin, kHz (10), bandwidth (5; "<" when 3 columns or less: narrower than the view shows),
 *   best dB (4), time on (4), last heard (4), state (5) */
#define SIGMON_LINE 38
void sigmon_line(const sigmon_t *m, int i, uint32_t now_ms, char *b, int n);
void sigmon_header(char *b, int n);                     /* the column names, aligned with sigmon_line */
const char *sigmon_state_name(sigmon_state_t s);
#endif
