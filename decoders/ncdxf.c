/* ncdxf.c — see ncdxf.h */
#include "ncdxf.h"
#include <math.h>
#include <stdbool.h>
#include <string.h>

/* slot order, grid squares as ncdxf.org/beacon/beaconlocations.html lists them */
const ncdxf_beacon_t ncdxf_beacons[NCDXF_N] = {
    { "4U1UN",  "United Nations", "FN30as" },
    { "VE8AT",  "Canada",         "CP38gh" },
    { "W6WX",   "USA",            "CM97bd" },
    { "KH6RS",  "Hawaii",         "BL10ts" },
    { "ZL6B",   "New Zealand",    "RE78tw" },
    { "VK6RBP", "Australia",      "OF87av" },
    { "JA2IGY", "Japan",          "PM84jk" },
    { "RR9O",   "Russia",         "NO14kx" },
    { "VR2B",   "Hong Kong",      "OL72bg" },
    { "4S7B",   "Sri Lanka",      "MJ96wv" },
    { "ZS6DN",  "South Africa",   "KG33xi" },
    { "5Z4B",   "Kenya",          "KI88kv" },
    { "4X6TU",  "Israel",         "KM72jb" },
    { "OH2B",   "Finland",        "KP20eh" },
    { "CS3B",   "Madeira",        "IM12jt" },
    { "LU4AA",  "Argentina",      "GF05tj" },
    { "OA4B",   "Peru",           "FH17mw" },
    { "YV5B",   "Venezuela",      "FK60nd" },
};
const uint32_t ncdxf_hz[NCDXF_BANDS] = { 14100000u, 18110000u, 21150000u, 24930000u, 28200000u };

int ncdxf_band(uint32_t dial_hz, int lo_hz, int hi_hz)
{
    for (int b = 0; b < NCDXF_BANDS; ++b) {
        int64_t a = (int64_t)ncdxf_hz[b] - dial_hz;          /* the beacon's audio frequency */
        if (a >= lo_hz && a <= hi_hz) return b;
    }
    return -1;
}

int ncdxf_on_air(int band, int64_t utc_ms, int *ms_left)
{
    if (utc_ms < 0) utc_ms = 0;
    int64_t in_cycle = utc_ms % (NCDXF_N * (int64_t)NCDXF_SLOT_MS);
    int slot = (int)(in_cycle / NCDXF_SLOT_MS);
    if (ms_left) *ms_left = NCDXF_SLOT_MS - (int)(in_cycle % NCDXF_SLOT_MS);
    return ((slot - band) % NCDXF_N + NCDXF_N) % NCDXF_N;
}

void ncdxf_rx_init(ncdxf_rx_t *r, float fs, ncdxf_report_fn fn, void *ctx)
{
    memset(r, 0, sizeof *r);
    r->fs = fs; r->report = fn; r->ctx = ctx;
    r->slot = -1; r->band = -1; r->blk_bin = -1;
}

/* the q-quantile of v[0..n-1] (n <= NCDXF_BINS): a counting pass over 0.25 dB bins */
static float quantile(const float *v, int n, float q, uint16_t *h)
{
    float lo = v[0], hi = v[0];
    for (int i = 1; i < n; ++i) { if (v[i] < lo) lo = v[i]; if (v[i] > hi) hi = v[i]; }
    enum { NB = 512 };
    memset(h, 0, NB * sizeof h[0]);
    float w = (hi - lo) / NB + 1e-6f;
    for (int i = 0; i < n; ++i) { int k = (int)((v[i] - lo) / w); h[k < NB ? k : NB - 1]++; }
    int want = (int)(q * n), acc = 0;
    for (int k = 0; k < NB; ++k) { acc += h[k]; if (acc > want) return lo + (k + 0.5f) * w; }
    return hi;
}

static float mean_db(const float *db, int a, int b)       /* power mean of bins [a, b), in dB */
{
    double e = 0;
    for (int i = a; i < b; ++i) e += pow(10.0, db[i] / 10.0);
    return (float)(10.0 * log10(e / (b - a) + 1e-30));
}

/* the first run in s[from, to) at or above `on` lasting at least minlen bins, dropouts of
 * up to 2 bins (20 ms) bridged (a Morse gap is 55 ms at 22 wpm and still splits a run) */
static bool find_run(const float *s, int from, int to, float on, int minlen, int *rs, int *re)
{
    for (int i = from, run0 = -1, gap = 0; i < to; ++i) {
        if (s[i] >= on) { if (run0 < 0) run0 = i; gap = 0; }
        else if (run0 >= 0 && ++gap > 2) {
            if (i - gap + 1 - run0 >= minlen) { *rs = run0; *re = i - gap + 1; return true; }
            run0 = -1; gap = 0;
        }
        if (run0 >= 0 && i == to - 1 && to - run0 >= minlen) { *rs = run0; *re = to; return true; }
    }
    return false;
}

/* w->sm = db smoothed over sm bins (power mean). The noise: the slot is mostly signal (the
 * call sign is half on, the dashes take 4 s), so take the low quantiles, which are noise.
 * The smoothed levels of noise spread by a dB or two (more with a narrower filter); the
 * spread, from the 5 % and 20 % points, puts the mean noise power above the 10 % point
 * (Gaussian in dB: 1.28 sigma). *fl: the mean noise (dB); *on: the level a dash keeps. */
static void smooth(const float *db, int nbins, int sm, ncdxf_scratch_t *w, float *fl, float *on)
{
    float *s = w->sm;
    for (int i = 0; i < nbins; ++i) {
        double e = 0; int k = 0;
        for (int j = i - sm / 2; j <= i + sm / 2; ++j) if (j >= 0 && j < nbins) { e += pow(10.0, db[j] / 10.0); ++k; }
        s[i] = (float)(10.0 * log10(e / k + 1e-30));
    }
    const float q05 = quantile(s, nbins, 0.05f, w->hist), q20 = quantile(s, nbins, 0.20f, w->hist);
    float sig = (q20 - q05) / 0.80f;
    if (sig < 0.3f) sig = 0.3f;
    *fl = quantile(s, nbins, 0.10f, w->hist) + 1.28f * sig;
    *on = *fl + 1.0f + 1.5f * sig;
}

int ncdxf_analyse(const float *db, int nbins, float *snr_db, ncdxf_scratch_t *w)
{
    enum { RUN = 75, IN = 60 };                              /* a dash is >= 0.75 s; 0.6 s windows */
    const float *s = w->sm;
    if (snr_db) *snr_db = 0;
    if (nbins > NCDXF_BINS || nbins < 4 * RUN) return 0;
    /* the first dash: the first long run (a Morse dah is 165 ms at 22 wpm). Smoothed over
     * 30 ms, the 55 ms gaps of the call sign split it into short runs. A weak dash breaks
     * up at 30 ms; then 90 ms, which a weak call sign's gaps still split (their level stays
     * near the noise). */
    float fl, on;
    int start, end;
    smooth(db, nbins, 3, w, &fl, &on);
    if (!find_run(s, 0, nbins, on, RUN, &start, &end)) {
        float fl9, on9;
        smooth(db, nbins, 9, w, &fl9, &on9);
        if (!find_run(s, 0, nbins, on9, RUN + 5, &start, &end)) return 0;
    }
    const float d1 = mean_db(db, start, end);
    if (snr_db) *snr_db = d1 - fl;
    /* the 10 W dash: the loudest 0.6 s window starting in the 0.4 s after the first ends
     * (windows that take in the gap only come out lower); heard if it stands 1.5 dB over
     * the noise (a 0.6 s mean of noise moves by a few tenths of a dB) */
    float best = -1e30f;
    for (int a = end + 3; a <= end + 40 && a + IN <= nbins; ++a) {
        float m = mean_db(db, a, a + IN);
        if (m > best) best = m;
    }
    if (best < fl + 1.5f) return 1;
    /* the 1 W and 0.1 W dashes are 10 and 20 dB below it, so they can only be heard when the
     * 10 W dash is strong enough to stand out as a run of its own. Its start gives the
     * dash period, and the middle 0.6 s of each later dash is measured where it falls
     * (a window reaching into the dash before would read high). */
    int s2, e2;
    if (!find_run(s, end + 1, end + 60 < nbins ? end + 60 + RUN : nbins, on, 60, &s2, &e2) || s2 > end + 40) return 2;
    const int per = s2 - start;
    int n = 2;
    for (int k = 3; k <= 4; ++k) {
        int a = start + (k - 1) * per + (per - IN) / 2;
        if (a + IN > nbins || mean_db(db, a, a + IN) < fl + 1.5f) break;
        ++n;
    }
    return n;
}

static void finish_slot(ncdxf_rx_t *r)
{
    if (r->slot >= 0 && r->band >= 0 && r->ngot >= NCDXF_BINS * 9 / 10 && r->report) {
        for (int i = 1; i < NCDXF_BINS; ++i) if (!r->got[i]) r->db[i] = r->db[i - 1];   /* fill the few missing blocks */
        if (!r->got[0]) r->db[0] = r->db[1];
        float snr;
        int d = ncdxf_analyse(r->db, NCDXF_BINS, &snr, &r->w);
        int beacon = ncdxf_on_air(r->band, r->slot * NCDXF_SLOT_MS, NULL);
        r->report(r->band, beacon, d, snr, r->ctx);
    }
    memset(r->got, 0, sizeof r->got);
    r->ngot = 0;
}

void ncdxf_rx_push(ncdxf_rx_t *r, const float *x, size_t n, int64_t t0_ms, int band)
{
    const double ms_per = 1000.0 / r->fs;
    const int blk = (int)(r->fs * NCDXF_BLK_MS / 1000.0f + 0.5f);
    for (size_t i = 0; i < n; ++i) {
        if (r->blk_n == 0) {                                 /* a new block: which slot and bin */
            int64_t t = t0_ms + (int64_t)(i * ms_per);
            int64_t slot = t / NCDXF_SLOT_MS;
            if (slot != r->slot || band != r->band) {
                if (slot != r->slot) finish_slot(r);
                else { memset(r->got, 0, sizeof r->got); r->ngot = 0; }   /* retuned mid-slot: start again */
                r->slot = slot; r->band = band;
            }
            int bin = (int)((t % NCDXF_SLOT_MS) / NCDXF_BLK_MS);
            r->blk_bin = bin >= 0 && bin < NCDXF_BINS ? bin : -1;
            r->blk_e = 0;
        }
        r->blk_e += (double)x[i] * x[i];
        if (++r->blk_n >= blk) {
            if (r->blk_bin >= 0) {
                r->db[r->blk_bin] = (float)(10.0 * log10(r->blk_e / blk + 1e-20));
                if (!r->got[r->blk_bin]) { r->got[r->blk_bin] = 1; r->ngot++; }
            }
            r->blk_n = 0;
        }
    }
}
