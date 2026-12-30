/* sigmon.h — signal monitor: which signals the panorama has shown, how strong, how
 * wide, how often and when last.
 *
 * The application gives it each panorama frame (dBm per column, as the spectrum shows it)
 * with the frame's frequency scale. Each frame:
 *   - the noise floor is the 30th percentile of the columns (smoothed; taken afresh when
 *     the scale changes, e.g. another zoom; not smoothed in a scan, where each frame is
 *     another stretch of the band with its own floor);
 *   - a signal is a group of columns at least SIGMON_EDGE_DB over the floor (one quieter
 *     column inside it is bridged) whose strongest column is at least the threshold over
 *     the floor (default SIGMON_THR_DB). Its frequency is the peak, refined to a fraction
 *     of a column with a parabola; its edges give its bandwidth (CW, SSB, AM look different);
 *   - each signal goes to the entry it overlaps, or a new one. A new entry shows only after
 *     SIGMON_CONFIRM looks within the pending time, each within about a column of it (a noise
 *     peak seldom comes back at the same place), and is dropped unseen if it does not.
 * Entries are in absolute Hz, so they stay when the radio is retuned; one the frame did not
 * see (outside its span, in a blank column, at the LO) is left alone.
 *
 * A look: how often one frequency is looked at. Without a scan that is every frame (about
 * 10 a second); in a scan (sigmon_set_look) once a sweep, 0.4 s for 2 MHz to about 4 s for
 * 30 MHz. The times below are for frames; each is at least the given number of looks:
 *   pending SIGMON_PEND_MS or 4 looks, LIVE SIGMON_LIVE_MS or 2.5 looks, BURST
 *   SIGMON_BURST_MS or 4 looks, the eviction guard 0.5 s or 2 looks.
 * States, from the time since last heard and the share of recent looks it was in (duty, 16
 * looks of memory):
 *   LIVE  heard within the LIVE time and in at least half the recent looks (steady);
 *   BURST heard within the BURST time otherwise (comes and goes, or just stopped);
 *   HEARD heard earlier.
 * Pinned entries are never evicted and survive sigmon_clear(). With the table full, a new
 * signal replaces the entry heard longest ago that is not live, pinned or within the
 * eviction guard, else it is dropped (counted: evicted, dropped).
 * Columns at SPEC_NO_DATA_DB and within +-max(1 kHz, 1.5 columns) of the tuner LO (its DC
 * offset) do not count. Pure C, no allocation: the caller owns the sigmon_t and gives it
 * the entries (sigmon_attach; the firmware takes SIGMON_CAP of them, 8 KB, from the heap
 * while the monitor is on); sigmon_push takes about 2 KB of stack. */
#ifndef SIGMON_H
#define SIGMON_H
#include <stdint.h>
#include <stdbool.h>

#define SIGMON_CAP      256      /* entries at most (a scan of up to 30 MHz: 256 rows, VK3TR's choice) */
#define SIGMON_COLS_MAX 400      /* columns per frame, at most (SPEC_COLS 380) */
#define SIGMON_THR_DB   10.0f    /* default threshold over the floor, and the lowest the screen
                                  * offers: each column is the strongest of ~5 FFT bins, and at 8 dB
                                  * a noise peak still showed once in 300 s (host test) */
#define SIGMON_EDGE_DB  5.0f     /* a signal's extent: columns this far over the floor */
#define SIGMON_CONFIRM  3        /* looks before a new entry shows */
#define SIGMON_PEND_MS  2000     /* a new entry not confirmed within this of its first look is dropped */
#define SIGMON_LIVE_MS  1500
#define SIGMON_BURST_MS 10000
#define SIGMON_DET_MAX  48       /* signals taken from one frame: the strongest */
#define SIGMON_MATCH_HZ 300      /* a signal within this of an entry's edges is that entry (at least a column) */
#define SIGMON_SB_HZ    4500     /* AM: a sideband's reach from its carrier (broadcast audio to 4.5 kHz;
                                  * the next channel is 5 kHz away on HF, 9 or 10 kHz on MW) */
#define SIGMON_SB_DB    6.0f     /* AM: a sideband is at least this under its carrier (overnight on HF,
                                  * the split-off sideband rows were 17-23 dB under) */

#define SIGMON_STEADY   160      /* car (0..255): a carrier when at least this (its peak stays within 25 Hz) */
#define SIGMON_SB_SEEN  3        /* sb: sidebands seen this often on each side make a carrier AM */
#define SIGMON_MW_LO_HZ 520000u    /* the MW broadcast band (9 kHz channels 531-1602/1701, 10 kHz 530-1700): no CW there */
#define SIGMON_MW_HI_HZ 1710000u
#define SIGMON_SB_MW_HZ 10000    /* MW: an AM carrier's sidebands reach this far (audio to ~9-10 kHz on the radio) */
#define SIGMON_WFM_HZ   60000    /* this wide or wider: broadcast FM */
#define SIGMON_AIR_LO_HZ 117975000u  /* the aeronautical VHF band (ICAO Annex 10): AM voice and AM data only */
#define SIGMON_AIR_HI_HZ 137000000u
#define SIGMON_AIR_MAX_HZ 16000  /* airband: this wide or wider is not one AM channel (VDL Mode 2 data, or two) */
#define SIGMON_FM_LO_HZ 87500000u  /* the FM broadcast band (ITU, all regions): a station is one row */
#define SIGMON_FM_HI_HZ 108000000u
#define SIGMON_FM_GAP_HZ 30000   /* FM band: pieces of a station this close in a frame are one signal (its
                                  * spectrum in a 12.8 ms block is lumps with deep dips between: on the radio,
                                  * 2026-12-31, 101.9 MHz showed as four rows 30-50 kHz wide in a scan) */
#define SIGMON_FM_MIN_HZ 10000   /* FM band: a piece this wide (or one joining a row this wide) is a station's */
#define SIGMON_FM_HALF_HZ 100000 /* FM band: a piece whose power centres this near a station's row is part of
                                  * it (a station is about 200 kHz wide; two 200 kHz apart stay two rows) */
#define SIGMON_SPUR_CAP 60       /* spurs remembered (the FRAM record, app/spurs.h; with a 50 ohm load an
                                  * HF scan showed 47 rows on the owner's radio, 2026-12-30) */
#define SIGMON_SPUR_TOL_HZ 1500  /* a peak this near a spur's width is the spur (a scan reads a carrier up
                                  * to 0.8 kHz off: its columns are 316 Hz; measured into the load) */

enum { SIGMON_USED = 1, SIGMON_PIN = 2, SIGMON_FINE = 4 };   /* FINE: its peak was measured finely enough to judge car */
typedef struct {
    uint32_t hz;                 /* peak frequency */
    uint32_t lo_hz, hi_hz;       /* edges (SIGMON_EDGE_DB over the floor) */
    uint32_t first_ms, last_ms;  /* first and last heard */
    uint32_t on_ms;              /* time heard in all */
    int16_t  snr10, best10;      /* last and strongest peak over the floor, 0.1 dB */
    uint16_t hits;               /* looks heard (stops at 65535) */
    uint8_t  duty;               /* share of recent looks heard, 255 = all */
    uint8_t  flags;              /* SIGMON_USED, SIGMON_PIN, SIGMON_FINE */
    uint8_t  car;                /* how steady its peak is, 255 = always within 25 Hz (a carrier) */
    uint8_t  sb;                 /* sidebands seen near it, weaker: low side (bits 0-3), high side (4-7) */
    int8_t   skew;               /* its lower half over its upper, 0.25 dB (USB > 0, LSB < 0) */
    uint8_t  spare;
    float    fm_w, fm_wf;        /* FM band: its pieces' power, and power x (Hz above SIGMON_FM_LO_HZ), fading */
} sigmon_ent_t;

/* what a signal looks like (sigmon_class), from its own spectrum over the looks:
 *   AM   a steady carrier with sidebands on both sides (seen beside it, or in its own width);
 *   CAR  a steady narrow carrier, on all the time (a beacon, an idle AM station, a spur);
 *   CW   a steady narrow carrier that comes and goes;
 *   USB, LSB  no steady carrier, 1.2-4.5 kHz wide, 1.5 dB or more stronger in its lower (USB)
 *        or upper (LSB) half: speech is strongest at 300-800 Hz, next to the suppressed carrier;
 *   SSB  the same, the halves level;
 *   NFM  no steady carrier, 6-15 kHz wide;
 *   WFM  60 kHz or wider; in the FM broadcast band (87.5-108 MHz), 10 kHz or wider with no steady
 *        carrier (that band has no NFM). There a station's pieces make one row, centred where their
 *        power centres, on the 50 kHz raster once 60 kHz wide;
 *   In the airband (117.975-137 MHz) everything narrower than 16 kHz is AM but a steady narrow carrier
 *        (CAR); a voice's bursts are AM from their first looks (a scan sees them a few times only).
 *   ?    too few looks (6), no fine peak (WIDE and x1 without the bins' positions), or none of these.
 * The steadiness needs the peak to a few Hz: the bins' positions (sigmon_push pos), or columns of
 * 60 Hz or less. Host-tested on synthetic signals; data modes (FT8, RTTY) are not told apart. */
typedef enum { SC_UNKNOWN = 0, SC_AM, SC_USB, SC_LSB, SC_SSB, SC_CW, SC_CARRIER, SC_NFM, SC_WFM, SC_N } sigmon_class_t;

/* a spur: a signal the radio makes itself (marked with a 50 ohm load on the antenna socket):
 * its peak, and half its width (a wide noise hump moves its peak within it) */
typedef struct { uint32_t hz; uint16_t half_hz; uint16_t spare; } sigmon_spur_t;

typedef enum { SM_NONE = 0, SM_PENDING, SM_LIVE, SM_BURST, SM_HEARD } sigmon_state_t;
typedef enum { SM_BY_FREQ = 0, SM_BY_LEVEL, SM_BY_TIME, SM_BY_RECENT, SM_SORTS } sigmon_sort_t;

typedef struct sigmon {
    sigmon_ent_t *e;             /* the entries (sigmon_attach); none: the monitor sees but keeps nothing */
    int      cap;                /* how many */
    float    floor_db;           /* noise floor, dBm (in a scan, the last frame's) */
    float    thr_db;             /* threshold over the floor */
    double   hpc;                /* the last frame's Hz per column */
    double   span_lo, span_hi;   /* the last frame's span, Hz */
    uint32_t last_ms;            /* the last frame's time (0: none yet) */
    uint32_t look_ms;            /* a scan's sweep time (0: no scan, every frame is a look) */
    uint32_t frames, evicted, dropped;
    bool     have_floor;
    bool     am;                 /* the radio is in AM: merge sidebands into their carrier (sigmon_set_am) */
    const sigmon_spur_t *spur;   /* signals not to list (sigmon_set_spurs); kept by sigmon_init */
    int      nspur;
    uint32_t spur_hidden;        /* signals taken as spurs, since sigmon_init */
} sigmon_t;

/* start afresh: the entries are kept (all cleared), and the look time */
void sigmon_init(sigmon_t *m, float thr_db);
/* the entries to use (cap at most SIGMON_CAP), all cleared; NULL, 0: none */
void sigmon_attach(sigmon_t *m, sigmon_ent_t *e, int cap);
void sigmon_clear(sigmon_t *m);                         /* forget all but the pinned entries */
/* AM (and SAM): a signal within SIGMON_SB_HZ of a LIVE carrier heard in the same frame, and at
 * least SIGMON_SB_DB weaker, is taken as that carrier's sideband: it makes no entry of its own
 * (a pinned entry still takes it). The gap between a carrier and its sideband can fall to the
 * floor, so the edges alone split them (overnight on 49 m: a row 4 kHz off each strong carrier).
 * Off in the other modes: a weak CW or SSB signal next to a strong one is a signal. */
void sigmon_set_am(sigmon_t *m, bool on);
/* spurs: a signal whose peak is within SIGMON_SPUR_TOL_HZ (at least 2 columns) of a spur's
 * width makes no entry. The caller owns the list; NULL, 0: none */
void sigmon_set_spurs(sigmon_t *m, const sigmon_spur_t *s, int n);
bool sigmon_is_spur(const sigmon_t *m, double hz, double hz_per_col);
/* the entries shown (not pending) and not pinned, as spurs added to s[0..*n-1] (at most cap; one
 * already covered by a spur is not added again), the list then sorted by frequency; returns how
 * many were added. The caller then
 * clears the table (sigmon_clear) and saves the list. */
int  sigmon_spurs_add(const sigmon_t *m, uint32_t now_ms, sigmon_spur_t *s, int *n, int cap);
/* a scan: each frequency is looked at once in look_ms (its sweep time); 0: no scan */
void sigmon_set_look(sigmon_t *m, uint32_t look_ms);
/* every time in the table dt_ms later: a pause (a scan's LISTEN holds the table) leaves no gap */
void sigmon_shift(sigmon_t *m, uint32_t dt_ms);
/* one frame: db[0..n-1] in dBm; column c spans centre_hz + (c - n/2) * hz_per_col upwards. pos
 * (or NULL): where each column's strongest FFT bin is, 1/127 column from its middle
 * (spec_fft_peak_pos): a peak's frequency to a few Hz, where the columns alone give 100-200 Hz */
void sigmon_push(sigmon_t *m, const float *db, const int8_t *pos, int n, double centre_hz, double hz_per_col, double lo_hz, uint32_t now_ms);
sigmon_state_t sigmon_state(const sigmon_t *m, int i, uint32_t now_ms);
int  sigmon_count(const sigmon_t *m, uint32_t now_ms, int *live);   /* entries shown (not pending); live: how many LIVE */
/* the entries shown (not pending), pinned first, then by `by`; idx gets up to max entry numbers */
int  sigmon_list(const sigmon_t *m, sigmon_sort_t by, uint32_t now_ms, uint8_t *idx, int max);
void sigmon_pin(sigmon_t *m, int i, bool on);
/* one table line for entry i, SIGMON_LINE characters:
 *   pin, kHz (9; to 10 Hz for a carrier measured finely, or in a narrow view), mode (3,
 *   sigmon_class), bandwidth (5; "<" when 3 columns or less: narrower than the view shows),
 *   best dB (4), time on (4), last heard (4), state (5) */
#define SIGMON_LINE 41
void sigmon_line(const sigmon_t *m, int i, uint32_t now_ms, char *b, int n);
void sigmon_header(char *b, int n);                     /* the column names, aligned with sigmon_line */
const char *sigmon_state_name(sigmon_state_t s);
sigmon_class_t sigmon_class(const sigmon_t *m, int i);
const char *sigmon_class_name(sigmon_class_t c);       /* 3 characters at most */
#endif
