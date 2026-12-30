/* sigmon: the signal monitor (ui/sigmon.c) on synthetic panorama frames. The noise is
 * shaped as the firmware's columns are: each column the strongest of 5 FFT bins of
 * exponential power, around -120 dBm. */
#include "sigmon.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

#define N    380
#define X1   (160000.0 / N)                    /* 421 Hz a column (160 kHz) */
#define NF   (-120.0)
static uint32_t rnd_s = 1;
static double urand(void) { rnd_s = rnd_s * 1664525u + 1013904223u; return ((rnd_s >> 8) + 0.5) / 16777216.0; }
static double noise_pw(void) { double m = 0; for (int i = 0; i < 5; ++i) { double p = -log(urand()); if (p > m) m = p; } return m; }

typedef struct { double hz, snr_db, bw_hz; } sig_t;   /* bw 0: a carrier (one column's worth) */
/* a frame: noise, then each signal's power added in the columns it covers */
static void frame(float *db, double centre, double hpc, const sig_t *s, int ns)
{
    const double x0 = centre - (N / 2) * hpc;
    for (int c = 0; c < N; ++c) {
        double p = noise_pw();
        const double f0 = x0 + c * hpc, f1 = f0 + hpc;
        for (int k = 0; k < ns; ++k) {
            const double a = pow(10.0, s[k].snr_db / 10.0) * 1.9;   /* over the floor, as the floor is the noise's 30th percentile */
            if (s[k].bw_hz <= 0) {                                 /* a carrier: a bin-wide peak, its neighbours a little */
                const double d = (s[k].hz - (f0 + 0.5 * hpc)) / hpc;
                if (fabs(d) < 1.5) p += a * exp(-d * d * 2.0);
            } else if (f1 > s[k].hz - s[k].bw_hz / 2 && f0 < s[k].hz + s[k].bw_hz / 2) {
                p += a * (0.3 + 0.7 * urand());                    /* a voice: uneven across its width */
            }
        }
        db[c] = (float)(NF + 10.0 * log10(p));
    }
}

/* for the modes: carriers (bw 0) and bands lo..hi (speech-like, `tilt` dB weaker at hi than at lo),
 * with the bins' peak per column as spec_fft_peak_pos gives it: a carrier's column its true place,
 * any other column a random one (the strongest bin of noise or speech wanders) */
typedef struct { double hz, snr_db, lo_hz, hi_hz, tilt_db; } sg_t;
static void frame2(float *db, int8_t *pos, double centre, double hpc, const sg_t *s, int ns)
{
    const double x0 = centre - (N / 2) * hpc;
    for (int c = 0; c < N; ++c) {
        double p = noise_pw(), pc = 0;
        const double f0 = x0 + c * hpc, f1 = f0 + hpc, fm = f0 + 0.5 * hpc;
        int8_t ps = (int8_t)(urand() * 128.0 - 64.0);
        for (int k = 0; k < ns; ++k) {
            const double a = pow(10.0, s[k].snr_db / 10.0) * 1.9;
            if (s[k].lo_hz >= s[k].hi_hz) {
                const double d = (s[k].hz - fm) / hpc;
                if (fabs(d) < 1.5) { const double q = a * exp(-d * d * 2.0); p += q; if (q > pc && fabs(d) <= 0.5) { pc = q; ps = (int8_t)lround(d * 127.0); } }
            } else if (f1 > s[k].lo_hz && f0 < s[k].hi_hz) {
                const double t = (fm - s[k].lo_hz) / (s[k].hi_hz - s[k].lo_hz);
                p += a * (0.3 + 0.7 * urand()) * pow(10.0, -0.1 * s[k].tilt_db * (t < 0 ? 0 : t > 1 ? 1 : t));
            }
        }
        db[c] = (float)(NF + 10.0 * log10(p));
        pos[c] = ps;
    }
}

/* a broadcast FM station in one 12.8 ms FFT block: its instantaneous frequency dwells where the audio
 * puts it, so the block shows lumps a few kHz wide scattered over about +-75 kHz, ragged, with dips under
 * the monitor's edge between them (on the radio, 2026-12-31: 101.9 MHz as four rows 30-50 kHz wide) */
static void frame_fm(float *db, double centre, double hpc, const double *st, const double *snr, int ns)
{
    const double x0 = centre - (N / 2) * hpc;
    double p[N];
    for (int c = 0; c < N; ++c) p[c] = noise_pw();
    for (int k = 0; k < ns; ++k) {
        const double a = pow(10.0, snr[k] / 10.0) * 1.9;
        for (int l = 0; l < 7; ++l) {                          /* the dwell lumps */
            double g = 0; for (int q = 0; q < 4; ++q) g += urand() - 0.5;
            const double f = st[k] + g * 55000.0, w = 2000.0 + 6000.0 * urand(), pk = a * (0.2 + 0.8 * urand());
            for (int c = 0; c < N; ++c) {
                const double d = (x0 + (c + 0.5) * hpc - f) / w;
                if (fabs(d) < 3.0) p[c] += pk * exp(-d * d);
            }
        }
    }
    for (int c = 0; c < N; ++c) db[c] = (float)(NF + 10.0 * log10(p[c]));
}

int main(void)
{
    static sigmon_t m;
    static sigmon_ent_t ents[SIGMON_CAP];
    sigmon_attach(&m, ents, SIGMON_CAP);
    float db[N];
    uint32_t t = 1000;
    const double lo = 7000000.0;               /* x1: the spectrum centre is the LO */

    /* noise only: nothing shows */
    sigmon_init(&m, 0);
    CHECK(m.thr_db == SIGMON_THR_DB, "default threshold %.1f", m.thr_db);
    for (int i = 0; i < 3000; ++i, t += 100) { frame(db, lo, X1, NULL, 0); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    int live; int shown = sigmon_count(&m, t, &live);
    CHECK(shown == 0, "noise only, 300 s: %d signals shown", shown);
    CHECK(fabs(m.floor_db - (NF + 1.9)) < 1.5, "floor %.1f dBm (expect about %.1f)", m.floor_db, NF + 1.9);
    printf("noise only, 3000 frames: %d shown, floor %.1f dBm\n", shown, m.floor_db);

    /* a steady carrier, 25 dB: LIVE within a few frames, its frequency within a quarter column */
    sigmon_init(&m, 0);
    const sig_t c1 = { lo + 23437.0, 25, 0 };
    for (int i = 0; i < 5; ++i, t += 100) { frame(db, lo, X1, &c1, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    uint8_t ix[SIGMON_CAP];
    int n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    CHECK(n == 1, "one carrier: %d entries", n);
    if (n == 1) {
        const sigmon_ent_t *e = &m.e[ix[0]];
        CHECK(sigmon_state(&m, ix[0], t) == SM_LIVE, "carrier LIVE (%s)", sigmon_state_name(sigmon_state(&m, ix[0], t)));
        CHECK(fabs((double)e->hz - c1.hz) < X1 / 4, "carrier at %lu Hz (true %.0f, error %.0f Hz)", (unsigned long)e->hz, c1.hz, (double)e->hz - c1.hz);
        CHECK(e->hi_hz - e->lo_hz <= (uint32_t)(4 * X1), "carrier bandwidth %lu Hz", (unsigned long)(e->hi_hz - e->lo_hz));
        CHECK(e->best10 > 200 && e->best10 < 300, "carrier level %+.1f dB", e->best10 / 10.0);
        printf("carrier 25 dB: %lu Hz (error %+.0f Hz), bandwidth %lu Hz, %+.1f dB\n", (unsigned long)e->hz, (double)e->hz - c1.hz,
               (unsigned long)(e->hi_hz - e->lo_hz), e->best10 / 10.0);
    }
    /* a new signal is hidden for its first two frames */
    sigmon_init(&m, 0);
    for (int i = 0; i < 2; ++i, t += 100) { frame(db, lo, X1, &c1, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    CHECK(sigmon_count(&m, t, NULL) == 0, "hidden for %d frames", SIGMON_CONFIRM - 1);

    /* it stops: BURST after 1.5 s, HEARD after 10 s; its time on stays */
    sigmon_init(&m, 0);
    for (int i = 0; i < 50; ++i, t += 100) { frame(db, lo, X1, &c1, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    const uint32_t on5 = n ? m.e[ix[0]].on_ms : 0;
    CHECK(n == 1 && on5 >= 4800 && on5 <= 5100, "5 s on: on_ms %lu", (unsigned long)on5);
    for (int i = 0; i < 20; ++i, t += 100) { frame(db, lo, X1, NULL, 0); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    CHECK(n == 1 && sigmon_state(&m, ix[0], t) == SM_BURST, "stopped 2 s: BURST (%s)", sigmon_state_name(sigmon_state(&m, ix[0], t)));
    for (int i = 0; i < 90; ++i, t += 100) { frame(db, lo, X1, NULL, 0); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    CHECK(n == 1 && sigmon_state(&m, ix[0], t) == SM_HEARD, "stopped 11 s: HEARD (%s)", sigmon_state_name(sigmon_state(&m, ix[0], t)));
    CHECK(n == 1 && m.e[ix[0]].on_ms == on5, "time on kept (%lu)", (unsigned long)m.e[ix[0]].on_ms);

    /* a burst, 1 frame in 8: BURST, not LIVE, and one entry */
    sigmon_init(&m, 0);
    const sig_t b1 = { lo - 41000.0, 20, 0 };
    for (int i = 0; i < 80; ++i, t += 100) { frame(db, lo, X1, &b1, i % 8 == 0); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    CHECK(n == 1 && sigmon_state(&m, ix[0], t) == SM_BURST && m.e[ix[0]].hits == 10,
          "burst 1 in 8: %d entries, %s, %d hits", n, n ? sigmon_state_name(sigmon_state(&m, ix[0], t)) : "-", n ? m.e[ix[0]].hits : 0);

    /* a voice 2.4 kHz wide, uneven: one entry, its bandwidth about right */
    sigmon_init(&m, 0);
    const sig_t v1 = { lo + 52000.0, 18, 2400 };
    for (int i = 0; i < 60; ++i, t += 100) { frame(db, lo, X1, &v1, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    CHECK(n == 1, "voice: %d entries", n);
    if (n == 1) {
        const sigmon_ent_t *e = &m.e[ix[0]];
        const double bw = (double)(e->hi_hz - e->lo_hz);
        CHECK(bw > 1500 && bw < 3800, "voice bandwidth %.0f Hz (2400)", bw);
        CHECK(e->lo_hz > v1.hz - 1200 - 2 * X1 && e->hi_hz < v1.hz + 1200 + 2 * X1, "voice edges %lu..%lu", (unsigned long)e->lo_hz, (unsigned long)e->hi_hz);
        printf("voice 2.4 kHz: one entry, %lu..%lu Hz (bandwidth %.0f)\n", (unsigned long)e->lo_hz, (unsigned long)e->hi_hz, bw);
    }

    /* an AM station: a 40 dB carrier, its sidebands 2.5-4 kHz either side (speech, there in
     * 7 frames of 10) with the floor between, and a weaker station 6 kHz up (beyond SIGMON_SB_HZ). Off AM each
     * sideband is a row (the split seen overnight on 49 m); in AM they join the carrier and
     * the neighbour stays */
    {
        const double fc = lo + 31000.0;
        const sig_t am[4] = { { fc, 40, 0 }, { fc - 3250.0, 20, 1500 }, { fc + 3250.0, 20, 1500 }, { fc + 6000.0, 20, 0 } };
        for (int pass = 0; pass < 2; ++pass) {
            sigmon_init(&m, 0);
            sigmon_set_am(&m, pass == 1);
            for (int i = 0; i < 100; ++i, t += 100) {
                const sig_t s[4] = { am[0], am[1], am[2], am[3] };
                const bool talk = urand() < 0.7;
                sig_t only[2] = { am[0], am[3] };
                if (talk) frame(db, lo, X1, s, 4); else frame(db, lo, X1, only, 2);
                sigmon_push(&m, db, NULL, N, lo, X1, lo, t);
            }
            n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
            int car = 0, nb = 0;
            for (int k = 0; k < n; ++k) {
                if (fabs((double)m.e[ix[k]].hz - fc) < X1) car++;
                if (fabs((double)m.e[ix[k]].hz - (fc + 6000.0)) < X1) nb++;
            }
            if (pass == 0) CHECK(n >= 4, "AM off: %d entries (carrier, 2 sidebands, neighbour)", n);
            else CHECK(n == 2 && car == 1 && nb == 1, "AM: %d entries (carrier %d, neighbour %d; expect 2: 1, 1)", n, car, nb);
            printf("AM station, sidebands 2.5-4 kHz, neighbour 6 kHz up, AM %s: %d entries\n", pass ? "on" : "off", n);
        }
        /* in AM a pinned entry on a sideband still takes it */
        sigmon_init(&m, 0);
        for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, &am[1], 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        CHECK(n == 1, "sideband alone: %d entries", n);
        if (n == 1) {
            const int pi = ix[0];
            sigmon_pin(&m, pi, true);
            sigmon_set_am(&m, true);
            const uint16_t h0 = m.e[pi].hits;
            for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, am, 3); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
            CHECK(m.e[pi].hits > h0 + 5, "pinned sideband in AM: hits %u -> %u", h0, m.e[pi].hits);
        }
    }

    /* at the LO (its DC offset) and in blank columns: nothing */
    sigmon_init(&m, 0);
    const sig_t at_lo = { lo + 400.0, 30, 0 };
    for (int i = 0; i < 20; ++i, t += 100) { frame(db, lo, X1, &at_lo, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    CHECK(sigmon_count(&m, t, NULL) == 0, "a carrier 400 Hz from the LO: ignored");
    sigmon_init(&m, 0);
    const sig_t c2 = { lo - 60000.0, 25, 0 };
    for (int i = 0; i < 20; ++i, t += 100) {
        frame(db, lo, X1, &c2, 1);
        for (int c = 0; c < N / 3; ++c) db[c] = -140.0f;       /* below the 10 kHz floor: blank */
        sigmon_push(&m, db, NULL, N, lo, X1, lo, t);
    }
    CHECK(sigmon_count(&m, t, NULL) == 0 && fabs(m.floor_db - (NF + 1.9)) < 1.5, "blank columns: no signal, floor %.1f", m.floor_db);

    /* retuned 30 kHz, and then zoomed to 40 kHz on the dial: still the same entry */
    sigmon_init(&m, 0);
    for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, &c1, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    const double lo2 = lo + 30000.0;
    for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo2, X1, &c1, 1); sigmon_push(&m, db, NULL, N, lo2, X1, lo2, t); }
    const double x4 = 40000.0 / N, dial = c1.hz - 5000.0;
    for (int i = 0; i < 10; ++i, t += 100) { frame(db, dial, x4, &c1, 1); sigmon_push(&m, db, NULL, N, dial, x4, dial - 12000.0, t); }
    n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    CHECK(n == 1 && m.e[ix[0]].hits == 30, "retune and zoom: %d entries, %d hits", n, n ? m.e[ix[0]].hits : 0);
    CHECK(n == 1 && fabs((double)m.e[ix[0]].hz - c1.hz) < x4, "after the zoom: %lu Hz (true %.0f)", n ? (unsigned long)m.e[ix[0]].hz : 0ul, c1.hz);
    /* out of the span: left alone (still LIVE-able later, its duty not run down) */
    const uint8_t duty0 = n ? m.e[ix[0]].duty : 0;
    for (int i = 0; i < 20; ++i, t += 100) { frame(db, lo + 500000.0, X1, NULL, 0); sigmon_push(&m, db, NULL, N, lo + 500000.0, X1, lo + 500000.0, t); }
    CHECK(n == 1 && m.e[ix[0]].duty == duty0, "out of the span: duty kept (%d -> %d)", duty0, n ? m.e[ix[0]].duty : 0);

    /* the threshold: a 13 dB carrier with the threshold at 10 dB, not at 15 */
    sigmon_init(&m, 15);
    const sig_t w13 = { lo + 61000.0, 13, 0 };
    for (int i = 0; i < 30; ++i, t += 100) { frame(db, lo, X1, &w13, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    CHECK(sigmon_count(&m, t, NULL) == 0, "13 dB, threshold 15: not shown");
    sigmon_init(&m, 10);
    for (int i = 0; i < 30; ++i, t += 100) { frame(db, lo, X1, &w13, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    shown = sigmon_count(&m, t, NULL);
    CHECK(shown == 1, "13 dB, threshold 10: shown (%d)", shown);

    /* 50 steady carriers for 40 entries: 40 kept, the rest dropped, none evicted (all live) */
    sigmon_attach(&m, ents, 40);
    sigmon_init(&m, 0);
    sig_t many[50];
    for (int k = 0; k < 50; ++k)   /* -75..-15 kHz and +5..+65 kHz, 2.5 kHz apart */
        many[k] = (sig_t){ k < 25 ? lo - 75000.0 + k * 2500.0 : lo + 5000.0 + (k - 25) * 2500.0, 20.0 + k % 7, 0 };
    for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, many, 50); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    shown = sigmon_count(&m, t, &live);
    CHECK(shown == 40 && m.dropped > 0 && m.evicted == 0, "50 carriers: %d shown, %lu dropped, %lu evicted", shown,
          (unsigned long)m.dropped, (unsigned long)m.evicted);
    /* pin one, they all stop; 5 new ones come in 15 s later: they replace old ones, not the pinned */
    n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    const int pinned = ix[3];
    sigmon_pin(&m, pinned, true);
    for (int i = 0; i < 150; ++i, t += 100) { frame(db, lo, X1, NULL, 0); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    sig_t fresh[5];
    for (int k = 0; k < 5; ++k) fresh[k] = (sig_t){ lo + 68000.0 + k * 2500.0, 22, 0 };   /* where none was */
    for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, fresh, 5); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
    shown = sigmon_count(&m, t, &live);
    CHECK(live == 5 && m.evicted >= 4 && (m.e[pinned].flags & SIGMON_PIN), "5 new for old: %d live, %lu evicted, the pinned kept",
          live, (unsigned long)m.evicted);
    n = sigmon_list(&m, SM_BY_RECENT, t, ix, SIGMON_CAP);
    CHECK(n > 0 && ix[0] == pinned, "pinned first in the list");
    CHECK(n > 5 && sigmon_state(&m, ix[1], t) == SM_LIVE, "then the most recent (LIVE)");
    n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
    bool lv = true; for (int k = 2; k < n; ++k) lv &= m.e[ix[k - 1]].best10 >= m.e[ix[k]].best10;
    CHECK(lv, "by level: strongest first");
    n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
    bool fq = true; for (int k = 2; k < n; ++k) fq &= m.e[ix[k - 1]].hz < m.e[ix[k]].hz;
    CHECK(fq, "by frequency: rising");
    sigmon_clear(&m);
    CHECK(sigmon_count(&m, t, NULL) == 1 && (m.e[pinned].flags & SIGMON_PIN), "clear keeps only the pinned");
    sigmon_pin(&m, pinned, false);
    sigmon_clear(&m);
    CHECK(sigmon_count(&m, t, NULL) == 0, "unpinned, then clear: empty");
    sigmon_attach(&m, ents, SIGMON_CAP);

    /* a scan, 4-6 MHz, as the firmware sweeps it: 120 kHz steps, each frame one step's I/Q
     * (+-60 kHz of its LO used, the rest blank), every other sweep shifted half a step so an
     * LO's dead zone is seen from the other plan, 16 ms a step, the look the last sweep's time.
     * 48 carriers: on plan A's step edges (= plan B's LOs), on plan A's LOs, and between; all
     * rising 10 dB over 5.00-5.30 MHz and 10 dB up beyond (the floor is each step's own; a
     * step meets up to 4 dB of the ramp. A sharp 10 dB step inside one I/Q step would give
     * that step false rows: one floor for the frame).
     * Each carrier one entry, all LIVE, on for about the time scanned, nothing else; one that
     * stops goes BURST, then HEARD after 4 looks or 10 s. */
    {
        const double f0 = 4000000.0, f1 = 6000000.0, ST = 120000.0;
        static sig_t sc[48];
        for (int k = 0; k < 48; ++k) {
            const double base = f0 + 120000.0 * (k / 3 + 1);                    /* 4.12 .. 5.92 MHz */
            sc[k] = (sig_t){ k % 3 == 0 ? base : k % 3 == 1 ? base - 60000.0 : base - 31700.0, 18.0 + k % 5, 0 };
        }
        sc[47].hz = 5150000.0;                                                     /* in the noisy stretch */
        sigmon_init(&m, 0);
        sigmon_set_look(&m, 0);
        uint32_t t0 = t, sweep0 = t, look = 0;
        int sweeps = 0, stopped = 0;
        for (int plan = 0; t - t0 < 60000u; plan ^= 1) {
            for (double c = f0 + (plan ? 0.0 : ST / 2); c - ST / 2 < f1; c += ST, t += 16) {
                frame(db, c, X1, sc, 48 - stopped);
                for (int q = 0; q < N; ++q) {
                    const double f = c + (q - N / 2 + 0.5) * X1;
                    if (fabs(f - c) > ST / 2 || f < f0 || f > f1) db[q] = -140.0f;
                    else if (f >= 5000000.0) db[q] += f < 5300000.0 ? (float)((f - 5000000.0) / 30000.0) : 10.0f;
                }
                sigmon_push(&m, db, NULL, N, c, X1, c, t);
            }
            look = t - sweep0; sweep0 = t; sweeps++;
            sigmon_set_look(&m, look);
            if (t - t0 >= 40000u && !stopped) stopped = 1;                         /* the last (5.15 MHz) stops at 40 s */
        }
        int live2 = 0, one = 1, onok = 1;
        const int shown2 = sigmon_count(&m, t, &live2);
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        for (int k = 0; k < 47; ++k) {
            int hits = 0, ii = -1;
            for (int q = 0; q < n; ++q) if (fabs((double)m.e[ix[q]].hz - sc[k].hz) < 2 * X1) { hits++; ii = ix[q]; }
            if (hits != 1) { one = 0; printf("  carrier %.1f kHz: %d entries\n", sc[k].hz / 1e3, hits); }
            else if (m.e[ii].on_ms < 45000u || m.e[ii].on_ms > 70000u) { onok = 0; printf("  carrier %.1f kHz: on %lu ms\n", sc[k].hz / 1e3, (unsigned long)m.e[ii].on_ms); }
        }
        CHECK(one && shown2 == 48, "scan 4-6 MHz: each carrier one entry (%d shown, expect 48)", shown2);
        CHECK(live2 == 47, "scan: %d LIVE (expect 47: one stopped)", live2);
        CHECK(onok, "scan: each carrier on 45-70 s of 60");
        int si = -1;
        for (int q = 0; q < n; ++q) if (fabs((double)m.e[ix[q]].hz - 5150000.0) < 2 * X1) si = ix[q];
        CHECK(si >= 0 && sigmon_state(&m, si, t) == SM_HEARD, "scan: stopped 20 s ago, HEARD (%s)", si >= 0 ? sigmon_state_name(sigmon_state(&m, si, t)) : "-");
        printf("scan 4-6 MHz: %d sweeps of %lu ms, %d shown, %d live, %lu frames\n", sweeps, (unsigned long)look, shown2, live2, (unsigned long)m.frames);
        /* a sweep of 30 MHz, 4 s: 4 looks is 16 s, so a signal 12 s gone is still BURST */
        sigmon_set_look(&m, 4000);
        CHECK(si >= 0 && sigmon_state(&m, si, m.e[si].last_ms + 12000u) == SM_BURST && sigmon_state(&m, si, m.e[si].last_ms + 17000u) == SM_HEARD,
              "a 4 s sweep: BURST to 16 s, then HEARD");
        sigmon_set_look(&m, 0);
    }

    /* modes, from the bins' peaks (pos): 60 looks of each at x1 */
    {
        static int8_t pos[N];
        const double f = lo + 30137.0;                            /* off a column's middle */
        struct { const char *what; sg_t s[3]; int ns, keyed; sigmon_class_t want; } M[] = {
            { "AM, sidebands joined",   { { f, 30, 0, 0, 0 }, { 0, 14, f - 4500, f + 4500, 0 } }, 2, 0, SC_AM },
            { "AM, sidebands apart",    { { f, 30, 0, 0, 0 }, { 0, 16, f - 4200, f - 2500, 0 }, { 0, 16, f + 2500, f + 4200, 0 } }, 3, 0, SC_AM },
            { "USB speech",             { { 0, 18, f + 300, f + 2900, 9 } }, 1, 0, SC_USB },
            { "LSB speech",             { { 0, 18, f - 2900, f - 300, -9 } }, 1, 0, SC_LSB },
            { "CW, keyed",              { { f, 22, 0, 0, 0 } }, 1, 1, SC_CW },
            { "a steady carrier",       { { f, 22, 0, 0, 0 } }, 1, 0, SC_CARRIER },
            { "NFM, 12 kHz",            { { 0, 14, f - 6000, f + 6000, 0 } }, 1, 0, SC_NFM },
        };
        for (unsigned q = 0; q < sizeof M / sizeof M[0]; ++q) {
            sigmon_init(&m, 0);
            for (int i = 0; i < 60; ++i, t += 100) {
                const bool on = !M[q].keyed || (i / 3) % 2 == 0;      /* keyed: 3 looks on, 3 off */
                frame2(db, pos, lo, X1, M[q].s, on ? M[q].ns : 0);
                sigmon_push(&m, db, pos, N, lo, X1, lo, t);
            }
            n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
            const sigmon_class_t got = n ? sigmon_class(&m, ix[0]) : SC_UNKNOWN;
            CHECK(n == 1 && got == M[q].want, "%s: %d entries, %s (expect 1, %s)", M[q].what, n, sigmon_class_name(got), sigmon_class_name(M[q].want));
            if (M[q].s[0].lo_hz >= M[q].s[0].hi_hz && n)
                CHECK(fabs((double)m.e[ix[0]].hz - f) <= 10.0, "%s: carrier %lu Hz, %+.0f Hz off", M[q].what, (unsigned long)m.e[ix[0]].hz, (double)m.e[ix[0]].hz - f);
            char ln[64]; if (n) sigmon_line(&m, ix[0], t, ln, sizeof ln);
            printf("%-22s %s\n", M[q].what, n ? ln : "(none)");
        }
        /* MW in a scan (4 s looks): a weak station, fading under the threshold now and then, is not CW
         * (on the radio: 594.00, 636.00 as CW). On the 9 kHz raster AM, off it CAR; on 40 m, CW */
        {
            struct { double c, f; sigmon_class_t want; const char *what; } W[] = {
                { 600000.0, 594000.0, SC_AM, "MW 594 kHz, fading" },
                { 600000.0, 597300.0, SC_CARRIER, "MW 597.3 kHz (off the raster), fading" },
                { lo, f, SC_CW, "7 MHz, keyed, in a scan" },
                { 11880000.0, 11814990.0, SC_AM, "25 m 11814.99 kHz, fading" },     /* on the radio: CW */
                { 11800000.0, 11794140.0, SC_CARRIER, "25 m 11794.14 kHz (off the 5 kHz raster)" },
                { 14100000.0, 14060137.0, SC_CW, "20 m 14060.1 kHz, keyed (not a broadcast band)" },
            };
            for (unsigned q = 0; q < sizeof W / sizeof W[0]; ++q) {
                sigmon_init(&m, 0); sigmon_set_look(&m, 4000);
                const sg_t c1 = { W[q].f, 18, 0, 0, 0 };
                for (int i = 0; i < 40; ++i, t += 4000) {
                    frame2(db, pos, W[q].c, X1, &c1, (i / 2) % 2 == 0 ? 1 : 0);
                    sigmon_push(&m, db, pos, N, W[q].c, X1, W[q].c, t);
                }
                n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
                const sigmon_class_t got = n ? sigmon_class(&m, ix[0]) : SC_UNKNOWN;
                CHECK(n == 1 && got == W[q].want, "%s: %d entries, %s (expect %s)", W[q].what, n, sigmon_class_name(got), sigmon_class_name(W[q].want));
            }
            sigmon_set_look(&m, 0);
        }
        /* a sideband on one side of a carrier marked AM (by its width), the radio not in AM: no row of
         * its own (on the radio: 1030.0 beside 1026.00) */
        {
            sigmon_init(&m, 0);
            const sg_t am[3] = { { f, 34, 0, 0, 0 }, { 0, 16, f - 2000, f + 2000, 0 }, { 0, 14, f + 3600, f + 4300, 0 } };
            for (int i = 0; i < 60; ++i, t += 100) { frame2(db, pos, lo, X1, am, 3); sigmon_push(&m, db, pos, N, lo, X1, lo, t); }
            n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
            CHECK(n == 1 && sigmon_class(&m, ix[0]) == SC_AM, "AM by its width, a sideband on one side: %d entries (expect 1, AM)", n);
        }
        /* MW, a wideband station: sidebands out to 9-10 kHz (gaps from its core; the peak of one wanders
         * past 10 kHz), and the next station on its channel 9 or 18 kHz up, 12 dB weaker: two rows, both
         * AM (on the radio: 1018.2, 1034.1 beside 1026.00, 936.7 beside 927.00, as rows of their own) */
        for (int v = 0; v < 2; ++v) {
            const double fc = 1026000.0, nx = v ? 18000.0 : 9000.0;
            const sg_t mw[5] = { { fc, 34, 0, 0, 0 }, { 0, 16, fc - 2000, fc + 2000, 0 },
                                 { 0, 18, fc - 8200, fc - 5200, 0 },
                                 v ? (sg_t){ 0, 18, fc + 8800, fc + 10300, 0 } : (sg_t){ 0, 18, fc + 4800, fc + 7600, 0 },
                                 { fc + nx, 22, 0, 0, 0 } };
            sigmon_init(&m, 0);
            for (int i = 0; i < 80; ++i, t += 100) { frame2(db, pos, fc - 30137.0, X1, mw, 5); sigmon_push(&m, db, pos, N, fc - 30137.0, X1, fc - 30137.0, t); }
            n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
            int am = 0; bool next = false;
            for (int k = 0; k < n; ++k) {
                am += sigmon_class(&m, ix[k]) == SC_AM;
                if (fabs((double)m.e[ix[k]].hz - (fc + nx)) <= 20.0) next = true;
            }
            CHECK(n == 2 && am == 2 && next, "MW wideband station, sidebands to %s kHz, the next one %.0f kHz up: %d rows, %d AM, next %s (expect 2, 2, yes)",
                  v ? "10.3" : "8", nx / 1000.0, n, am, next ? "yes" : "no");
            for (int k = 0; k < n; ++k) { char ln[64]; sigmon_line(&m, ix[k], t, ln, sizeof ln); printf("  %s\n", ln); }
        }
        /* MW without a steady carrier: no SSB or NFM there. 1462.5-1471.5 kHz (the 1467 channel inside):
         * AM; 1471.6-1473.4 kHz (no channel inside): ? (on the radio: 1466.8 NFM, many SSB rows) */
        {
            struct { double lo, hi; sigmon_class_t want; } B[] = { { 1462500.0, 1471500.0, SC_AM }, { 1471600.0, 1473400.0, SC_UNKNOWN } };
            for (unsigned q = 0; q < 2; ++q) {
                sigmon_init(&m, 0);
                const sg_t bb = { 0, 18, B[q].lo, B[q].hi, 0 };
                for (int i = 0; i < 60; ++i, t += 100) { frame2(db, pos, 1440000.0, X1, &bb, 1); sigmon_push(&m, db, pos, N, 1440000.0, X1, 1440000.0, t); }
                n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
                const sigmon_class_t got = n ? sigmon_class(&m, ix[0]) : SC_N;
                CHECK(n == 1 && got == B[q].want, "MW %.1f-%.1f kHz, no carrier: %d rows, %s (expect %s)", B[q].lo / 1e3, B[q].hi / 1e3, n,
                      got == SC_N ? "-" : sigmon_class_name(got), sigmon_class_name(B[q].want));
            }
        }
        /* the shortwave broadcast bands without a steady carrier: no SSB or NFM. A voice's width with the
         * 11875 kHz channel inside: AM (on the radio: 11875.1 SSB); none inside: ?; 10 kHz wide (DRM, on
         * the radio 11839.5 NFM): ?. Beside them on 20 m, the same width is still SSB */
        {
            struct { double c, lo, hi; sigmon_class_t want; } B[] = {
                { 11880000.0, 11873900.0, 11876100.0, SC_AM }, { 11880000.0, 11876600.0, 11878600.0, SC_UNKNOWN },
                { 11880000.0, 11835000.0, 11844900.0, SC_UNKNOWN }, { 14230000.0, 14198900.0, 14201100.0, SC_SSB },
            };
            for (unsigned q = 0; q < sizeof B / sizeof B[0]; ++q) {
                sigmon_init(&m, 0);
                const sg_t bb = { 0, 18, B[q].lo, B[q].hi, 0 };
                for (int i = 0; i < 60; ++i, t += 100) { frame2(db, pos, B[q].c, X1, &bb, 1); sigmon_push(&m, db, pos, N, B[q].c, X1, B[q].c, t); }
                n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
                const sigmon_class_t got = n ? sigmon_class(&m, ix[0]) : SC_N;
                CHECK(n == 1 && got == B[q].want, "%.1f-%.1f kHz, no carrier: %d rows, %s (expect %s)", B[q].lo / 1e3, B[q].hi / 1e3, n,
                      got == SC_N ? "-" : sigmon_class_name(got), sigmon_class_name(B[q].want));
            }
        }
        /* a scan: the carrier at the top of one 120 kHz step, its sideband 8 kHz up at the bottom of the
         * next (another frame, 4 s looks): no row of its own (on the radio: 765.6 beside 774.00) */
        {
            const double fc = 774000.0, l0 = fc - 57000.0, l1 = fc + 63000.0;   /* two steps' LOs */
            const sg_t a1[2] = { { fc, 34, 0, 0, 0 }, { 0, 16, fc - 2000, fc + 2000, 0 } };
            const sg_t a2[1] = { { 0, 18, fc + 5400, fc + 8600, 0 } };
            sigmon_init(&m, 0); sigmon_set_look(&m, 300);
            for (int i = 0; i < 60; ++i, t += 300) {
                frame2(db, pos, l0, X1, a1, 2);
                for (int c = 0; c < N; ++c) if (fabs(l0 + (c - N / 2 + 0.5) * X1 - l0) > 60000.0) db[c] = -140.0f;
                sigmon_push(&m, db, pos, N, l0, X1, l0, t);
                frame2(db, pos, l1, X1, a2, 1);
                for (int c = 0; c < N; ++c) if (fabs(l1 + (c - N / 2 + 0.5) * X1 - l1) > 60000.0) db[c] = -140.0f;
                sigmon_push(&m, db, pos, N, l1, X1, l1, t + 20);
            }
            n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
            CHECK(n == 1 && sigmon_class(&m, ix[0]) == SC_AM, "scan: a sideband in the next step: %d rows (expect 1, AM)", n);
            sigmon_set_look(&m, 0);
        }
        /* without the bins' peaks, at x1: no mode (test_display: the columns alone missed by up to 124 Hz) */
        sigmon_init(&m, 0);
        const sg_t car = { f, 22, 0, 0, 0 };
        for (int i = 0; i < 60; ++i, t += 100) { frame2(db, pos, lo, X1, &car, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        n = sigmon_list(&m, SM_BY_LEVEL, t, ix, SIGMON_CAP);
        CHECK(n == 1 && sigmon_class(&m, ix[0]) == SC_UNKNOWN, "no bins' peaks at x1: mode ?");
    }

    /* sigmon_shift: a pause leaves the states and times as they were */
    {
        sigmon_init(&m, 0);
        const sig_t c3 = { lo + 41000.0, 20, 0 };
        for (int i = 0; i < 20; ++i, t += 100) { frame(db, lo, X1, &c3, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        char l0[64], l1[64];
        if (n) sigmon_line(&m, ix[0], t, l0, sizeof l0);
        t += 60000; sigmon_shift(&m, 60000);
        if (n) sigmon_line(&m, ix[0], t, l1, sizeof l1);
        CHECK(n == 1 && !strcmp(l0, l1) && sigmon_state(&m, ix[0], t) == SM_LIVE, "shift 60 s: the row as it was (\"%s\")", n ? l1 : "");
    }

    /* the table line */
    sigmon_init(&m, 0);
    m.hpc = X1;
    m.e[0] = (sigmon_ent_t){ 14074000u, 14072700u, 14075100u, 0, t - 3000, 125000, 230, 312, 900, 200, SIGMON_USED | SIGMON_PIN, 0, 0, 0, 0, 0, 0 };
    char line[64], hdr[64];
    sigmon_line(&m, 0, t, line, sizeof line);
    sigmon_header(hdr, sizeof hdr);
    CHECK(!strcmp(line, "*  14074.0 ?    2.4k  +31   2m   3s BURST"), "line \"%s\"", line);
    CHECK((int)strlen(line) == SIGMON_LINE && (int)strlen(hdr) == SIGMON_LINE, "line %d and header %d characters", (int)strlen(line), (int)strlen(hdr));
    m.hpc = 40000.0 / N / 4;                                    /* a narrow view: 10 Hz */
    m.e[0].last_ms = t; m.e[0].duty = 200; m.e[0].flags = SIGMON_USED; m.e[0].lo_hz = 14073980u; m.e[0].hi_hz = 14074060u;
    sigmon_line(&m, 0, t, line, sizeof line);
    CHECK(!strcmp(line, "  14074.00 ?    < 80  +31   2m  now LIVE "), "narrow line (3 columns of 26 Hz) \"%s\"", line);
    m.e[0].lo_hz = 14074000u - 600u; m.e[0].hi_hz = 14074000u + 663u; m.hpc = X1;      /* 3 columns: "<" */
    sigmon_line(&m, 0, t, line, sizeof line);
    CHECK(!strcmp(line, "   14074.0 ?   <1.3k  +31   2m  now LIVE "), "3 columns \"%s\"", line);
    printf("%s\n%s\n", hdr, line);

    /* SPUR: what is shown (not pinned) becomes a spur; a spur makes no entry again, a signal
     * beside it does; the list survives sigmon_init; marking again adds nothing twice */
    {
        static sigmon_spur_t sp[SIGMON_SPUR_CAP];
        int nsp = 0;
        sigmon_set_spurs(&m, NULL, 0);
        sigmon_init(&m, 0);
        const sig_t two[3] = { { lo + 23437.0, 25, 0 }, { lo - 41000.0, 25, 0 }, { lo + 61000.0, 20, 0 } };
        for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, two, 3); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        CHECK(n == 3, "spur set-up: %d entries", n);
        for (int k = 0; k < n; ++k) if (fabs((double)m.e[ix[k]].hz - two[2].hz) < 1000) sigmon_pin(&m, ix[k], true);
        int add = sigmon_spurs_add(&m, t, sp, &nsp, SIGMON_SPUR_CAP);
        CHECK(add == 2 && nsp == 2, "SPUR marks the 2 not pinned: %d added, %d stored", add, nsp);
        CHECK(sigmon_spurs_add(&m, t, sp, &nsp, SIGMON_SPUR_CAP) == 0 && nsp == 2, "marked again: nothing twice (%d)", nsp);
        sigmon_set_spurs(&m, sp, nsp);
        sigmon_clear(&m);                                       /* the pinned one stays */
        sigmon_init(&m, 0);                                     /* the spurs stay */
        CHECK(m.nspur == 2, "sigmon_init keeps the spurs (%d)", m.nspur);
        for (int i = 0; i < 30; ++i, t += 100) { frame(db, lo, X1, two, 2); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        n = sigmon_count(&m, t, NULL);
        CHECK(n == 0 && m.spur_hidden >= 60, "spurs make no entry: %d shown, %lu hidden", n, (unsigned long)m.spur_hidden);
        /* a carrier 1 kHz off a spur is the spur (a scan reads up to 0.8 kHz off); 5 kHz off is a signal */
        const sig_t near[2] = { { lo + 23437.0 + 1000.0, 25, 0 }, { lo - 41000.0 + 5000.0, 25, 0 } };
        for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, near, 2); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        CHECK(n == 1 && n && fabs((double)m.e[ix[0]].hz - near[1].hz) < X1, "beside a spur: %d entries (want the one 5 kHz off)", n);
        /* a wide noise hump: its whole width is the spur, wherever its peak falls inside it */
        nsp = 0; sigmon_set_spurs(&m, NULL, 0); sigmon_init(&m, 0);
        const sig_t hump = { lo + 30000.0, 20, 9000 };
        for (int i = 0; i < 30; ++i, t += 100) { frame(db, lo, X1, &hump, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        CHECK(sigmon_spurs_add(&m, t, sp, &nsp, SIGMON_SPUR_CAP) == 1 && sp[0].half_hz >= 3000, "hump: 1 spur, half width %u Hz", sp[0].half_hz);
        sigmon_set_spurs(&m, sp, nsp); sigmon_init(&m, 0);
        const sig_t hump2 = { lo + 30000.0 + 3000.0, 22, 0 };   /* its peak elsewhere in it */
        for (int i = 0; i < 30; ++i, t += 100) { frame(db, lo, X1, &hump2, 1); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        CHECK(sigmon_count(&m, t, NULL) == 0, "a peak inside the hump's width: %d shown", sigmon_count(&m, t, NULL));
        /* the list stops at its cap */
        nsp = SIGMON_SPUR_CAP - 1; sigmon_set_spurs(&m, NULL, 0); sigmon_init(&m, 0);
        for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, two, 2); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        CHECK(sigmon_spurs_add(&m, t, sp, &nsp, SIGMON_SPUR_CAP) == 1 && nsp == SIGMON_SPUR_CAP, "cap: %d stored", nsp);
        /* added after a higher one already kept: the list comes out by frequency */
        nsp = 1; sp[0] = (sigmon_spur_t){ (uint32_t)(lo + 70000.0), 100, 0 };
        sigmon_set_spurs(&m, NULL, 0); sigmon_init(&m, 0);
        for (int i = 0; i < 10; ++i, t += 100) { frame(db, lo, X1, two, 2); sigmon_push(&m, db, NULL, N, lo, X1, lo, t); }
        CHECK(sigmon_spurs_add(&m, t, sp, &nsp, SIGMON_SPUR_CAP) == 2 && nsp == 3 && sp[0].hz < sp[1].hz && sp[1].hz < sp[2].hz,
              "spurs by frequency: %lu %lu %lu", (unsigned long)sp[0].hz, (unsigned long)sp[1].hz, (unsigned long)sp[2].hz);
        sigmon_set_spurs(&m, NULL, 0);
        printf("spurs: marked 2 of 3 (1 pinned), then hidden; 1 kHz off hidden, 5 kHz off shown; a 9 kHz hump by its width\n");
    }

    /* the FM broadcast band (87.5-108 MHz): a station is one row, WFM, at its channel, in the x1 view and
     * in a scan; two stations 200 kHz apart stay two */
    {
        const double fst[3] = { 101100000.0, 101900000.0, 102100000.0 }, fsnr[3] = { 30.0, 35.0, 22.0 };
        sigmon_init(&m, 0); sigmon_set_look(&m, 0);
        for (int i = 0; i < 40; ++i, t += 100) {               /* x1, the dial on 101.9: the LO 12 kHz below */
            frame_fm(db, 101888000.0, X1, &fst[1], &fsnr[1], 1);
            sigmon_push(&m, db, NULL, N, 101888000.0, X1, 101888000.0, t);
        }
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        CHECK(n == 1 && sigmon_class(&m, ix[0]) == SC_WFM && fabs((double)m.e[ix[0]].hz - fst[1]) <= 5000.0,
              "FM x1: %d rows (expect 1 WFM at 101.900), first %.1f kHz %s", n, n ? m.e[ix[0]].hz / 1e3 : 0.0,
              n ? sigmon_class_name(sigmon_class(&m, ix[0])) : "-");
        /* a scan of 100.9-102.9 MHz as the firmware sweeps it (120 kHz steps, +-60 kHz used, plans alternate) */
        const double f0 = 100900000.0, f1 = 102900000.0, STP = 120000.0;
        sigmon_init(&m, 0); sigmon_set_look(&m, 0);
        uint32_t t0 = t, sw0 = t;
        for (int plan = 0; t - t0 < 40000u; plan ^= 1) {
            for (double c = f0 + (plan ? 0.0 : STP / 2); c - STP / 2 < f1; c += STP, t += 20) {
                frame_fm(db, c, X1, fst, fsnr, 3);
                for (int q = 0; q < N; ++q) {
                    const double f = c + (q - N / 2 + 0.5) * X1;
                    if (fabs(f - c) > STP / 2 || f < f0 || f > f1) db[q] = -140.0f;
                }
                sigmon_push(&m, db, NULL, N, c, X1, c, t);
            }
            sigmon_set_look(&m, t - sw0); sw0 = t;
        }
        n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
        int ok3 = n == 3;
        for (int k = 0; k < n; ++k) {
            const sigmon_ent_t *e = &m.e[ix[k]];
            printf("  FM scan row %.1f kHz %s, %.0f kHz wide\n", e->hz / 1e3, sigmon_class_name(sigmon_class(&m, ix[k])), (e->hi_hz - e->lo_hz) / 1e3);
            if (k < 3 && (sigmon_class(&m, ix[k]) != SC_WFM || e->hz != (uint32_t)fst[k])) ok3 = 0;
        }
        CHECK(ok3, "FM scan: %d rows (expect 3, WFM, at 101.100, 101.900 and 102.100 MHz)", n);
        sigmon_set_look(&m, 0);
        /* the same lumps at 146 MHz (no broadcast band): no merging across 30 kHz gaps there */
        const double nst = 146000000.0, nsnr = 35.0;
        sigmon_init(&m, 0);
        int most = 0;
        for (int i = 0; i < 40; ++i, t += 100) {
            frame_fm(db, nst, X1, &nst, &nsnr, 1);
            sigmon_push(&m, db, NULL, N, nst, X1, nst, t);
            const int c = sigmon_count(&m, t, NULL); if (c > most) most = c;
        }
        CHECK(most >= 2, "outside the FM band the lumps stay apart: up to %d rows", most);
    }

    /* the airband (117.975-137 MHz) is AM only: a keyed narrow carrier (a voice too weak for its sidebands)
     * is AM, not CW; a 14 kHz signal with no steady carrier is AM, not NFM (on the radio, 2026-12-31:
     * 122878.92 CW, 131999.0 NFM 14k); a steady carrier stays CAR; 30 kHz wide is not a voice channel.
     * The same keyed carrier at 146 MHz stays CW. */
    {
        static const struct { double lo, f, a, b; int keyed; sigmon_class_t want; const char *what; } AC[] = {
            { 122868000.0, 122878920.0, 0, 0, 1, SC_AM, "airband, a keyed narrow carrier" },
            { 131988000.0, 131999000.0, 131992000.0, 132006000.0, 1, SC_AM, "airband, 14 kHz, no steady carrier" },
            { 118188000.0, 118199950.0, 0, 0, 0, SC_CARRIER, "airband, a steady carrier" },
            { 127170000.0, 127199000.0, 127184000.0, 127214000.0, 0, SC_UNKNOWN, "airband, 30 kHz wide" },
            { 146588000.0, 146599000.0, 0, 0, 1, SC_CW, "146 MHz, a keyed narrow carrier" },
        };
        for (size_t k = 0; k < sizeof AC / sizeof AC[0]; ++k) {
            sigmon_init(&m, 0);
            int8_t pos[N];
            for (int i = 0; i < 80; ++i, t += 100) {
                const bool on = !AC[k].keyed || (i / 7) % 2 == 0;      /* 0.7 s on, 0.7 s off */
                sg_t g = AC[k].a > 0 ? (sg_t){ AC[k].f, 20.0, AC[k].a, AC[k].b, 0.0 } : (sg_t){ AC[k].f, 25.0, 0, 0, 0 };
                frame2(db, pos, AC[k].lo, X1, &g, on ? 1 : 0);
                if (AC[k].a > 0) for (int c = 0; c < N; ++c) pos[c] = (int8_t)(urand() * 254.0 - 127.0);   /* no steady peak */
                sigmon_push(&m, db, pos, N, AC[k].lo, X1, AC[k].lo, t);
            }
            n = sigmon_list(&m, SM_BY_FREQ, t, ix, SIGMON_CAP);
            const sigmon_class_t got = n ? sigmon_class(&m, ix[0]) : SC_N;
            CHECK(n == 1 && got == AC[k].want, "%s: %d rows, %s (expect %s)", AC[k].what, n, n ? sigmon_class_name(got) : "-",
                  sigmon_class_name(AC[k].want));
        }
    }

    printf("sigmon: %s\n", fails ? "FAILED" : "OK");
    return fails != 0;
}
