/* ncdxf.h — the NCDXF/IARU International Beacon Project: who is on the air, and whether
 * we hear them.
 *
 * Eighteen beacons take turns on five frequencies (14.100, 18.110, 21.150, 24.930 and
 * 28.200 MHz). Each sends for 10 s: its call sign at 22 wpm at 100 W, then four 1 s
 * dashes at 100 W, 10 W, 1 W and 0.1 W. Then it steps to the next higher band and the
 * next beacon in the list takes its place. The 3-minute cycle (18 x 10 s) starts at every
 * UTC minute divisible by 3, with 4U1UN on 14.100. So at slot s (0..17) of the cycle,
 * band b (0..4) carries beacon (s - b) mod 18: the clock says who is sending, no decoding
 * needed, as long as the clock is right to about a second.
 * (Northern California DX Foundation, ncdxf.org/beacon: schedule, transmission format,
 * and the grid squares from its beacon locations page.)
 *
 * The detector listens to the receiver's audio (CW mode, the beacon in the passband) in
 * 10 ms blocks over each 10 s slot. At the end of the slot it looks for the first dash
 * (a run of at least 0.75 s above the slot's noise floor; no Morse element is that long)
 * and then for each weaker dash in the second after the one before. It reports how many
 * dashes it heard (1 = 100 W only .. 4 = down to 0.1 W) and the first dash's level above
 * the floor (the signal-to-noise ratio in the CW filter).
 * Portable C99, no allocation, no platform headers: host-tested in host/test_ncdxf.c. */
#ifndef NCDXF_H
#define NCDXF_H
#include <stddef.h>
#include <stdint.h>

#define NCDXF_N      18
#define NCDXF_BANDS  5
#define NCDXF_SLOT_MS 10000
#define NCDXF_BLK_MS  10

typedef struct { const char *call, *where, *grid; } ncdxf_beacon_t;
extern const ncdxf_beacon_t ncdxf_beacons[NCDXF_N];
extern const uint32_t ncdxf_hz[NCDXF_BANDS];

/* The band whose beacon frequency falls within the passband [dial + lo, dial + hi]
 * (CW/USB: the audio is the signal minus the dial), or -1. */
int ncdxf_band(uint32_t dial_hz, int lo_hz, int hi_hz);
/* The beacon on band b at UTC utc_ms; *ms_left (if not NULL): until the slot ends. */
int ncdxf_on_air(int band, int64_t utc_ms, int *ms_left);

/* report: one per slot heard in full on one band; dashes 0 = not heard */
typedef void (*ncdxf_report_fn)(int band, int beacon, int dashes, float snr_db, void *ctx);

#define NCDXF_BINS (NCDXF_SLOT_MS / NCDXF_BLK_MS)    /* 1000 */
typedef struct { float sm[NCDXF_BINS]; uint16_t hist[512]; } ncdxf_scratch_t;   /* the analysis's work space */
typedef struct {   /* 10 KB: on the heap while the decoder runs (app/main.c) */
    float fs;
    ncdxf_report_fn report; void *ctx;
    int64_t slot;               /* the slot being collected (utc / 10 s), -1 none */
    int band;                   /* its band, -1 none */
    int blk_n;                  /* samples in the current block */
    int blk_bin;                /* the block's bin, -1 = outside the slot being collected */
    double blk_e;
    float db[NCDXF_BINS];       /* block power, dB */
    uint8_t got[NCDXF_BINS];
    int ngot;
    ncdxf_scratch_t w;
} ncdxf_rx_t;

void ncdxf_rx_init(ncdxf_rx_t *r, float fs, ncdxf_report_fn fn, void *ctx);
/* Audio x[0..n-1]; t0_ms: the UTC of x[0]; band: ncdxf_band() for the dial now (-1: not on
 * a beacon frequency; the slot is dropped). Slots are reported when the next one begins. */
void ncdxf_rx_push(ncdxf_rx_t *r, const float *x, size_t n, int64_t t0_ms, int band);
/* The analysis on its own (tests): dashes heard in one slot's block levels (dB). */
int ncdxf_analyse(const float *db, int nbins, float *snr_db, ncdxf_scratch_t *w);
#endif
