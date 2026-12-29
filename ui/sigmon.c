/* sigmon.c — see sigmon.h */
#include "sigmon.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define NODATA_DB  (-139.5f)     /* above SPEC_NO_DATA_DB (dsp/spec_fft.h): a blank column */
#define H_LO       (-200)        /* floor histogram: 1 dB bins from here (the panorama: -130 dBm and up) */
#define H_BINS     160
#define FLOOR_PCT  30            /* the floor: this percentile of the columns */
#define FLOOR_K    0.3f          /* its smoothing per frame */
#define DUTY_K     16            /* duty: 1/16 of the way per frame */

void sigmon_init(sigmon_t *m, float thr_db)
{
    memset(m, 0, sizeof *m);
    m->thr_db = thr_db > 0 ? thr_db : SIGMON_THR_DB;
}

void sigmon_clear(sigmon_t *m)
{
    for (int i = 0; i < SIGMON_N; ++i)
        if (!(m->e[i].flags & SIGMON_PIN)) memset(&m->e[i], 0, sizeof m->e[i]);
    m->evicted = m->dropped = 0;
}

void sigmon_set_am(sigmon_t *m, bool on) { m->am = on; }

sigmon_state_t sigmon_state(const sigmon_ent_t *e, uint32_t now)
{
    if (!(e->flags & SIGMON_USED)) return SM_NONE;
    if (e->hits < SIGMON_CONFIRM) return SM_PENDING;
    const uint32_t age = now - e->last_ms;
    if (age < SIGMON_LIVE_MS && e->duty >= 128) return SM_LIVE;
    if (age < SIGMON_BURST_MS) return SM_BURST;
    return SM_HEARD;
}

const char *sigmon_state_name(sigmon_state_t s)
{
    static const char *const N[] = { "", "new", "LIVE", "BURST", "HEARD" };
    return (unsigned)s < sizeof N / sizeof N[0] ? N[s] : "";
}

typedef struct { float c, lo, hi, snr; } det_t;   /* columns from x0 (float: 2 GHz in Hz would lose 128 Hz) */

/* an entry for a new signal: a free one, else the one heard longest ago that is not live or
 * pinned or heard in the last EVICT_MS (a new one still being confirmed: evicting it would let
 * signals take turns in one entry, none confirmed), else none (the signal is dropped) */
#define EVICT_MS 500
static sigmon_ent_t *new_entry(sigmon_t *m, uint32_t now)
{
    sigmon_ent_t *best = NULL;
    uint32_t best_age = 0;
    for (int i = 0; i < SIGMON_N; ++i) {
        sigmon_ent_t *e = &m->e[i];
        if (!(e->flags & SIGMON_USED)) return e;
        const uint32_t age = now - e->last_ms;
        if ((e->flags & SIGMON_PIN) || age < EVICT_MS || sigmon_state(e, now) == SM_LIVE) continue;
        if (!best || age > best_age) { best = e; best_age = age; }
    }
    if (!best) { m->dropped++; return NULL; }
    if (best->hits >= SIGMON_CONFIRM) m->evicted++;
    memset(best, 0, sizeof *best);
    return best;
}

static uint32_t hz_of(double f) { return f <= 0 ? 0 : f >= 4294967295.0 ? 4294967295u : (uint32_t)(f + 0.5); }

void sigmon_push(sigmon_t *m, const float *db, int n, double centre, double hpc, double lo, uint32_t now)
{
    if (n <= 0 || n > SIGMON_COLS_MAX || !(hpc > 0)) return;
    const double x0 = centre - (double)(n / 2) * hpc;          /* column 0's lower edge */
    const double lz = hpc * 1.5 > 1000.0 ? hpc * 1.5 : 1000.0;  /* the LO's DC zone */
    uint8_t ok[SIGMON_COLS_MAX];
    uint16_t h[H_BINS];
    memset(h, 0, sizeof h);
    int nok = 0;
    for (int c = 0; c < n; ++c) {
        const double f = x0 + ((double)c + 0.5) * hpc;
        ok[c] = db[c] > NODATA_DB && fabs(f - lo) > lz;
        if (!ok[c]) continue;
        int b = (int)floorf(db[c]) - H_LO;
        h[b < 0 ? 0 : b >= H_BINS ? H_BINS - 1 : b]++;
        nok++;
    }
    const uint32_t dt = m->last_ms ? now - m->last_ms : 100u;  /* the time this frame stands for */
    m->last_ms = now;
    m->frames++;
    if (nok < 16) return;                                       /* nothing to judge a floor by */
    int want = nok * FLOOR_PCT / 100, acc = 0, b = 0;
    while (b < H_BINS - 1 && acc + h[b] <= want) acc += h[b++];
    const float fl = (float)(b + H_LO) + 0.5f;
    if (!m->have_floor || fabs(hpc - m->hpc) > 0.01 * hpc) m->floor_db = fl;   /* first frame, or another scale */
    else m->floor_db += FLOOR_K * (fl - m->floor_db);
    m->have_floor = true;
    m->hpc = hpc; m->span_lo = x0; m->span_hi = x0 + n * hpc;

    /* the signals: groups at least EDGE over the floor whose peak is at least the threshold */
    const float T = m->floor_db + m->thr_db;
    const float E = m->floor_db + (m->thr_db < SIGMON_EDGE_DB ? m->thr_db : SIGMON_EDGE_DB);
    det_t d[SIGMON_DET_MAX];
    int nd = 0;
    for (int c = 0; c < n; ) {
        if (!(ok[c] && db[c] >= E)) { ++c; continue; }
        int a = c, z = c, p = c, j = c + 1;
        while (j < n) {
            if (ok[j] && db[j] >= E) { z = j; if (db[j] > db[p]) p = j; ++j; }
            else if (ok[j] && j + 1 < n && ok[j + 1] && db[j + 1] >= E) ++j;   /* one quieter column inside */
            else break;
        }
        c = z + 1;
        if (db[p] < T) continue;
        double fr = 0.0;                                        /* the peak between columns: a parabola */
        if (p > 0 && p < n - 1 && ok[p - 1] && ok[p + 1]) {
            const double y0 = db[p - 1], y1 = db[p], y2 = db[p + 1], q = y0 - 2.0 * y1 + y2;
            if (q < 0) { fr = 0.5 * (y0 - y2) / q; if (fr > 0.5) fr = 0.5; if (fr < -0.5) fr = -0.5; }
        }
        const det_t s = { (float)((double)p + 0.5 + fr), (float)a, (float)(z + 1), db[p] - m->floor_db };
        if (nd < SIGMON_DET_MAX) d[nd++] = s;
        else {                                                  /* keep the strongest */
            int w = 0; for (int k = 1; k < nd; ++k) if (d[k].snr < d[w].snr) w = k;
            if (s.snr > d[w].snr) d[w] = s;
        }
    }

    /* each signal to the entry it overlaps (the nearest), else a new one; two signals on one
     * entry in a frame (a voice in syllables) count once, with the stronger */
    const double tol = hpc > SIGMON_MATCH_HZ ? hpc : SIGMON_MATCH_HZ;
    bool hit[SIGMON_N];
    memset(hit, 0, sizeof hit);
    for (int k = 0; k < nd; ++k) {                              /* strongest first */
        int s = k; for (int q = k + 1; q < nd; ++q) if (d[q].snr > d[s].snr) s = q;
        const det_t t = d[s]; d[s] = d[k]; d[k] = t;
    }
    for (int k = 0; k < nd; ++k) {
        const double dhz = x0 + d[k].c * hpc, dlo = x0 + d[k].lo * hpc, dhi = x0 + d[k].hi * hpc;
        int best = -1; double bd = 0;
        for (int i = 0; i < SIGMON_N; ++i) {
            const sigmon_ent_t *e = &m->e[i];
            if (!(e->flags & SIGMON_USED)) continue;
            const double dist = fabs(dhz - (double)e->hz);
            /* a peak within about a column, or one peak inside the other's edges (a voice's peak
             * moves within its width; two signals side by side each have their peak outside the
             * other). An unconfirmed entry gets no margin on its edges (noise peaks scatter). */
            const double g = e->hits < SIGMON_CONFIRM ? 0.0 : tol;
            const bool over = dist <= tol ||
                              (dhz >= (double)e->lo_hz - g && dhz <= (double)e->hi_hz + g) ||
                              ((double)e->hz >= dlo - g && (double)e->hz <= dhi + g);
            if (over && (best < 0 || dist < bd)) { best = i; bd = dist; }
        }
        if (m->am && !(best >= 0 && (m->e[best].flags & SIGMON_PIN))) {   /* a carrier's sideband? */
            int c = 0;
            for (; c < SIGMON_N; ++c) {
                const sigmon_ent_t *e = &m->e[c];
                if (c == best || !hit[c] || sigmon_state(e, now) != SM_LIVE) continue;
                if (fabs(dhz - (double)e->hz) <= SIGMON_SB_HZ && e->snr10 >= (int)lrintf((d[k].snr + SIGMON_SB_DB) * 10.0f)) break;
            }
            if (c < SIGMON_N) continue;
        }
        sigmon_ent_t *e;
        if (best >= 0) {
            if (hit[best]) continue;
            e = &m->e[best];
            const double w = 1.0 / (e->hits < 8 ? e->hits + 1 : 8);   /* the mean of the first 8, then 1/8 */
            e->hz = hz_of(e->hz + (dhz - (double)e->hz) * w);
            e->lo_hz = hz_of(e->lo_hz + (dlo - (double)e->lo_hz) * w);
            e->hi_hz = hz_of(e->hi_hz + (dhi - (double)e->hi_hz) * w);
            if (e->hits < 65535) e->hits++;
        } else {
            e = new_entry(m, now);
            if (!e) continue;
            best = (int)(e - m->e);
            e->flags = SIGMON_USED;
            e->hz = hz_of(dhz); e->lo_hz = hz_of(dlo); e->hi_hz = hz_of(dhi);
            e->first_ms = now; e->hits = 1; e->duty = 160;     /* a steady signal shows LIVE at once */
            e->best10 = -32768;
        }
        hit[best] = true;
        const int s10 = (int)lrintf(d[k].snr * 10.0f);
        e->snr10 = (int16_t)(s10 > 32767 ? 32767 : s10);
        if (e->snr10 > e->best10) e->best10 = e->snr10;
        e->last_ms = now;
        e->on_ms += dt < 1000u ? dt : 1000u;
    }

    /* duty for the entries this frame could see; unconfirmed ones not heard again go */
    for (int i = 0; i < SIGMON_N; ++i) {
        sigmon_ent_t *e = &m->e[i];
        if (!(e->flags & SIGMON_USED)) continue;
        if (e->hits < SIGMON_CONFIRM && now - e->first_ms > SIGMON_PEND_MS) { memset(e, 0, sizeof *e); continue; }
        if (e->hz < m->span_lo || e->hz >= m->span_hi || fabs((double)e->hz - lo) <= lz) continue;
        e->duty = (uint8_t)(e->duty + ((hit[i] ? 255 : 0) - (int)e->duty) / DUTY_K);
    }
}

int sigmon_count(const sigmon_t *m, uint32_t now, int *live)
{
    int n = 0, l = 0;
    for (int i = 0; i < SIGMON_N; ++i) {
        const sigmon_state_t s = sigmon_state(&m->e[i], now);
        if (s <= SM_PENDING) continue;
        n++; l += s == SM_LIVE;
    }
    if (live) *live = l;
    return n;
}

/* a before b in the list: pinned first, then the key (frequency rising, the others falling) */
static bool before(const sigmon_ent_t *a, const sigmon_ent_t *b, sigmon_sort_t by)
{
    const bool pa = a->flags & SIGMON_PIN, pb = b->flags & SIGMON_PIN;
    if (pa != pb) return pa;
    switch (by) {
    case SM_BY_LEVEL:  if (a->best10 != b->best10) return a->best10 > b->best10; break;
    case SM_BY_TIME:   if (a->on_ms != b->on_ms) return a->on_ms > b->on_ms; break;
    case SM_BY_RECENT: if (a->last_ms != b->last_ms) return (int32_t)(a->last_ms - b->last_ms) > 0; break;
    default: break;
    }
    return a->hz < b->hz;
}

int sigmon_list(const sigmon_t *m, sigmon_sort_t by, uint32_t now, uint8_t *idx, int max)
{
    int n = 0;
    for (int i = 0; i < SIGMON_N && n < max; ++i) {
        if (sigmon_state(&m->e[i], now) <= SM_PENDING) continue;
        int j = n++;                                            /* insertion sort: 40 at most */
        while (j > 0 && before(&m->e[i], &m->e[idx[j - 1]], by)) { idx[j] = idx[j - 1]; --j; }
        idx[j] = (uint8_t)i;
    }
    return n;
}

void sigmon_pin(sigmon_t *m, int i, bool on)
{
    if (i < 0 || i >= SIGMON_N || !(m->e[i].flags & SIGMON_USED)) return;
    if (on) m->e[i].flags |= SIGMON_PIN; else m->e[i].flags &= (uint8_t)~SIGMON_PIN;
}

static void dur(char *b, int n, uint32_t ms)                    /* 4 characters: " 12s", " 45m", "  3h", " 2d" */
{
    const uint32_t s = ms / 1000u;
    if (s < 100u) snprintf(b, (size_t)n, "%3lus", (unsigned long)s);
    else if (s < 6000u) snprintf(b, (size_t)n, "%3lum", (unsigned long)(s / 60u));
    else if (s < 360000u) snprintf(b, (size_t)n, "%3luh", (unsigned long)(s / 3600u));
    else snprintf(b, (size_t)n, "%3lud", (unsigned long)(s / 86400u > 999u ? 999u : s / 86400u));
}

void sigmon_header(char *b, int n)
{
    snprintf(b, (size_t)n, " %10s %5s %4s %4s %4s %-5s", "kHz", "BW", "dB", "On", "Seen", "State");
}

void sigmon_line(const sigmon_t *m, int i, uint32_t now, char *b, int n)
{
    if (n > 0) b[0] = 0;
    if (i < 0 || i >= SIGMON_N || !(m->e[i].flags & SIGMON_USED)) return;
    const sigmon_ent_t *e = &m->e[i];
    char fq[16], bw[16], on[8], seen[8];
    if (m->hpc > 0 && m->hpc < 60.0) snprintf(fq, sizeof fq, "%.2f", e->hz / 1000.0);   /* narrow views: 10 Hz */
    else snprintf(fq, sizeof fq, "%.1f", e->hz / 1000.0);
    /* the width at the view's resolution; 3 columns or less (a carrier: its FFT spread) is "<"
     * that, narrower than the view can show */
    const uint32_t w = e->hi_hz > e->lo_hz ? e->hi_hz - e->lo_hz : 0;
    const bool lt = m->hpc > 0 && w <= 3.05 * m->hpc;
    if (w < 1000u) snprintf(bw, sizeof bw, lt ? "<%3lu" : "%4lu", (unsigned long)w);
    else if (w < 10000u) snprintf(bw, sizeof bw, lt ? "<%.1fk" : "%.1fk", w / 1000.0);
    else snprintf(bw, sizeof bw, lt ? "<%2luk" : "%3luk", (unsigned long)((w + 500u) / 1000u));
    dur(on, sizeof on, e->on_ms);
    const uint32_t age = now - e->last_ms;
    if (age < SIGMON_LIVE_MS) snprintf(seen, sizeof seen, " now"); else dur(seen, sizeof seen, age);
    const int best = e->best10 > -32768 ? (e->best10 + (e->best10 >= 0 ? 5 : -5)) / 10 : 0;
    snprintf(b, (size_t)n, "%c%10s %5s %+4d %4s %4s %-5s", (e->flags & SIGMON_PIN) ? '*' : ' ', fq, bw, best, on, seen,
             sigmon_state_name(sigmon_state(e, now)));
}
