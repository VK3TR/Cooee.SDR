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

void sigmon_attach(sigmon_t *m, sigmon_ent_t *e, int cap)
{
    m->e = cap > 0 ? e : NULL;
    m->cap = m->e ? (cap < SIGMON_CAP ? cap : SIGMON_CAP) : 0;
    if (m->e) memset(m->e, 0, (size_t)m->cap * sizeof m->e[0]);
}

void sigmon_init(sigmon_t *m, float thr_db)
{
    sigmon_ent_t *const e = m->e;
    const int cap = m->cap;
    const uint32_t look = m->look_ms;
    const sigmon_spur_t *const spur = m->spur;
    const int nspur = m->nspur;
    memset(m, 0, sizeof *m);
    sigmon_attach(m, e, cap);
    m->look_ms = look;
    m->spur = spur; m->nspur = nspur;
    m->thr_db = thr_db > 0 ? thr_db : SIGMON_THR_DB;
}

void sigmon_clear(sigmon_t *m)
{
    for (int i = 0; i < m->cap; ++i)
        if (!(m->e[i].flags & SIGMON_PIN)) memset(&m->e[i], 0, sizeof m->e[i]);
    m->evicted = m->dropped = 0;
}

void sigmon_set_look(sigmon_t *m, uint32_t look_ms) { m->look_ms = look_ms; }

void sigmon_shift(sigmon_t *m, uint32_t dt_ms)
{
    for (int i = 0; i < m->cap; ++i) {
        sigmon_ent_t *e = &m->e[i];
        if (!(e->flags & SIGMON_USED)) continue;
        e->first_ms += dt_ms; e->last_ms += dt_ms;
    }
    if (m->last_ms) m->last_ms += dt_ms;
}

/* the times, at least so many looks (sigmon.h) */
static uint32_t at_least(uint32_t ms, uint32_t look, uint32_t looks10) { const uint32_t l = look * looks10 / 10u; return l > ms ? l : ms; }
static uint32_t pend_ms(const sigmon_t *m)  { return at_least(SIGMON_PEND_MS, m->look_ms, 40); }
static uint32_t live_ms(const sigmon_t *m)  { return at_least(SIGMON_LIVE_MS, m->look_ms, 25); }
static uint32_t burst_ms(const sigmon_t *m) { return at_least(SIGMON_BURST_MS, m->look_ms, 40); }
static uint32_t evict_ms(const sigmon_t *m) { return at_least(500, m->look_ms, 20); }

void sigmon_set_am(sigmon_t *m, bool on) { m->am = on; }

static sigmon_state_t state_of(const sigmon_t *m, const sigmon_ent_t *e, uint32_t now);

void sigmon_set_spurs(sigmon_t *m, const sigmon_spur_t *s, int n)
{
    m->spur = n > 0 ? s : NULL;
    m->nspur = m->spur ? n : 0;
}

static bool near_spur(const sigmon_spur_t *s, int n, double hz, double tol)
{
    for (int k = 0; k < n; ++k)
        if (hz >= (double)s[k].hz - s[k].half_hz - tol && hz <= (double)s[k].hz + s[k].half_hz + tol) return true;
    return false;
}
static double spur_tol(double hpc) { return 2.0 * hpc > SIGMON_SPUR_TOL_HZ ? 2.0 * hpc : SIGMON_SPUR_TOL_HZ; }

bool sigmon_is_spur(const sigmon_t *m, double hz, double hpc)
{
    return m->nspur > 0 && near_spur(m->spur, m->nspur, hz, spur_tol(hpc));
}

int sigmon_spurs_add(const sigmon_t *m, uint32_t now, sigmon_spur_t *s, int *n, int cap)
{
    int added = 0;
    for (int i = 0; i < m->cap && *n < cap; ++i) {
        const sigmon_ent_t *e = &m->e[i];
        const sigmon_state_t st = state_of(m, e, now);
        if (st == SM_NONE || st == SM_PENDING || (e->flags & SIGMON_PIN)) continue;
        if (near_spur(s, *n, e->hz, 0.0)) continue;             /* already covered */
        const uint32_t lo = e->hz - (e->lo_hz < e->hz ? e->lo_hz : e->hz);
        const uint32_t hi = (e->hi_hz > e->hz ? e->hi_hz : e->hz) - e->hz;
        const uint32_t half = lo > hi ? lo : hi;
        s[*n] = (sigmon_spur_t){ e->hz, (uint16_t)(half < 65535u ? half : 65535u), 0 };
        ++*n; ++added;
    }
    for (int i = 1; i < *n; ++i) {                              /* by frequency (the console lists them so) */
        const sigmon_spur_t v = s[i];
        int j = i;
        for (; j > 0 && s[j - 1].hz > v.hz; --j) s[j] = s[j - 1];
        s[j] = v;
    }
    return added;
}

/* the MW broadcast band, and its channels (9 kHz, 10 kHz in the Americas): within tol Hz of one */
static bool in_mw(uint32_t hz) { return hz >= SIGMON_MW_LO_HZ && hz <= SIGMON_MW_HI_HZ; }
static bool mw_channel(double hz, double tol)
{
    const double r9 = fmod(hz, 9000.0), r10 = fmod(hz, 10000.0);
    return r9 <= tol || r9 >= 9000.0 - tol || r10 <= tol || r10 >= 10000.0 - tol;
}

/* The shortwave broadcast bands (ITU Radio Regulations, Article 5), where a carrier sits on a whole
 * multiple of 5 kHz (Appendix 11). Left out: the tropical bands (120, 90, 60 m) and 75 m, which are
 * shared with SSB utility or amateur stations, and 7200-7300 kHz, an amateur band in Region 2 and in
 * Australia. On the radio (2026-12-30, 11880 kHz) stations' carriers on 11814.99, 11825.00 and
 * 11940.00 kHz showed as CW or CAR, and weak stations as SSB or LSB. */
static const uint16_t SWBC_KHZ[][2] = {
    { 5900, 6200 }, { 7300, 7450 }, { 9400, 9900 }, { 11600, 12100 }, { 13570, 13870 },
    { 15100, 15800 }, { 17480, 17900 }, { 18900, 19020 }, { 21450, 21850 }, { 25670, 26100 },
};
static bool in_swbc(uint32_t hz)
{
    for (size_t k = 0; k < sizeof SWBC_KHZ / sizeof SWBC_KHZ[0]; ++k)
        if (hz >= SWBC_KHZ[k][0] * 1000u && hz <= SWBC_KHZ[k][1] * 1000u) return true;
    return false;
}
static bool swbc_channel(double hz, double tol) { const double r = fmod(hz, 5000.0); return r <= tol || r >= 5000.0 - tol; }

/* the FM broadcast band: a station's spectrum is ragged and up to 200 kHz wide, and a scan sees it in
 * 120 kHz steps, so it comes in pieces; they make one row (sigmon_push) */
static uint32_t hz_of(double f);
static bool in_air(double hz) { return hz >= SIGMON_AIR_LO_HZ && hz <= SIGMON_AIR_HI_HZ; }
static bool in_fmbc(double hz) { return hz >= SIGMON_FM_LO_HZ && hz <= SIGMON_FM_HI_HZ; }
/* an FM piece (power centre cen, edges dlo..dhi) and an FM row: one station's if it centres within a
 * station's half-width of the row, unless both are narrow (two carriers stay apart) */
static bool fm_joins(const sigmon_ent_t *e, double cen, double dlo, double dhi)
{
    if (!in_fmbc(cen) || !in_fmbc((double)e->hz)) return false;
    if (dhi - dlo < SIGMON_FM_MIN_HZ && e->hi_hz - e->lo_hz < SIGMON_FM_MIN_HZ) return false;
    return fabs(cen - (double)e->hz) <= SIGMON_FM_HALF_HZ;
}
/* a piece onto an FM row (pw: its power, cen its power centre): the row centres where all its pieces'
 * power does, fading (a scan's steps see a station in pieces cut by their edges, each centred off to
 * one side), on the 50 kHz raster once the row is WFM-wide (every region's channels are on it: 100 or
 * 200 kHz, 50 kHz in parts of Europe); its edges cover the pieces, at most a station's half-width out */
static void fm_onto(sigmon_ent_t *e, double cen, double dlo, double dhi, double pw)
{
    double lo = dlo < e->lo_hz ? dlo : e->lo_hz, hi = dhi > e->hi_hz ? dhi : e->hi_hz;
    e->fm_w = (float)(e->fm_w * 0.97 + pw);
    e->fm_wf = (float)(e->fm_wf * 0.97 + pw * (cen - SIGMON_FM_LO_HZ));
    double c = e->fm_w > 0 ? SIGMON_FM_LO_HZ + (double)e->fm_wf / e->fm_w : cen;
    if (hi - lo >= SIGMON_WFM_HZ) c = floor(c / 50000.0 + 0.5) * 50000.0;
    if (lo < c - SIGMON_FM_HALF_HZ) lo = c - SIGMON_FM_HALF_HZ;
    if (hi > c + SIGMON_FM_HALF_HZ) hi = c + SIGMON_FM_HALF_HZ;
    e->hz = hz_of(c); e->lo_hz = hz_of(lo); e->hi_hz = hz_of(hi);
}

static sigmon_state_t state_of(const sigmon_t *m, const sigmon_ent_t *e, uint32_t now)
{
    if (!(e->flags & SIGMON_USED)) return SM_NONE;
    if (e->hits < SIGMON_CONFIRM) return SM_PENDING;
    const uint32_t age = now - e->last_ms;
    if (age < live_ms(m) && e->duty >= 128) return SM_LIVE;
    if (age < burst_ms(m)) return SM_BURST;
    return SM_HEARD;
}

sigmon_state_t sigmon_state(const sigmon_t *m, int i, uint32_t now)
{
    return i >= 0 && i < m->cap ? state_of(m, &m->e[i], now) : SM_NONE;
}

const char *sigmon_state_name(sigmon_state_t s)
{
    static const char *const N[] = { "", "new", "LIVE", "BURST", "HEARD" };
    return (unsigned)s < sizeof N / sizeof N[0] ? N[s] : "";
}

typedef struct { float c, lo, hi, snr, skew, cen, pw; } det_t;   /* cen: power-weighted centre, columns; pw: power over the floor */   /* cen: power-weighted centre, columns */   /* columns from x0 (float: 2 GHz in Hz would lose 128 Hz);
                                                         * skew: dB, lower half over upper (NAN: too narrow) */

/* an entry for a new signal: a free one, else the one heard longest ago that is not live or
 * pinned or within the eviction guard (a new one still being confirmed: evicting it would let
 * signals take turns in one entry, none confirmed), else none (the signal is dropped) */
static sigmon_ent_t *new_entry(sigmon_t *m, uint32_t now)
{
    sigmon_ent_t *best = NULL;
    uint32_t best_age = 0;
    const uint32_t guard = evict_ms(m);
    for (int i = 0; i < m->cap; ++i) {
        sigmon_ent_t *e = &m->e[i];
        if (!(e->flags & SIGMON_USED)) return e;
        const uint32_t age = now - e->last_ms;
        if ((e->flags & SIGMON_PIN) || age < guard || state_of(m, e, now) == SM_LIVE) continue;
        if (!best || age > best_age) { best = e; best_age = age; }
    }
    if (!best) { m->dropped++; return NULL; }
    if (best->hits >= SIGMON_CONFIRM) m->evicted++;
    memset(best, 0, sizeof *best);
    return best;
}

static uint32_t hz_of(double f) { return f <= 0 ? 0 : f >= 4294967295.0 ? 4294967295u : (uint32_t)(f + 0.5); }

void sigmon_push(sigmon_t *m, const float *db, const int8_t *pos, int n, double centre, double hpc, double lo, uint32_t now)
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
    /* the time one look stands for: in a scan the sweep; else since the last frame, at most 1 s */
    const uint32_t dt0 = m->last_ms ? now - m->last_ms : 100u;
    const uint32_t dt = m->look_ms ? m->look_ms : dt0 < 1000u ? dt0 : 1000u;
    m->last_ms = now;
    m->frames++;
    if (nok < 16) return;                                       /* nothing to judge a floor by */
    int want = nok * FLOOR_PCT / 100, acc = 0, b = 0;
    while (b < H_BINS - 1 && acc + h[b] <= want) acc += h[b++];
    const float fl = (float)(b + H_LO) + 0.5f;
    if (!m->have_floor || m->look_ms || fabs(hpc - m->hpc) > 0.01 * hpc) m->floor_db = fl;   /* first frame, a scan, or another scale */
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
            else if (db[j] > NODATA_DB && in_fmbc(x0 + (j + 0.5) * hpc)) {   /* FM band: across a dip, or the LO's zone */
                int q = j + 1;
                while (q < n && (q - z) * hpc <= SIGMON_FM_GAP_HZ && db[q] > NODATA_DB && !(ok[q] && db[q] >= E)) ++q;
                if (q < n && (q - z) * hpc <= SIGMON_FM_GAP_HZ && ok[q] && db[q] >= E) j = q; else break;
            }
            else break;
        }
        c = z + 1;
        if (db[p] < T) continue;
        double fr = 0.0;                                        /* the peak between columns: from the bins, */
        if (pos) fr = pos[p] / 127.0;                           /* else a parabola through the columns */
        else if (p > 0 && p < n - 1 && ok[p - 1] && ok[p + 1]) {
            const double y0 = db[p - 1], y1 = db[p], y2 = db[p + 1], q = y0 - 2.0 * y1 + y2;
            if (q < 0) { fr = 0.5 * (y0 - y2) / q; if (fr > 0.5) fr = 0.5; if (fr < -0.5) fr = -0.5; }
        }
        float skew = NAN;                                       /* SSB: a voice is strongest near its carrier */
        if (z - a + 1 >= 4) {
            const int mid = (a + z + 1) / 2;
            double pl = 0, ph = 0;
            for (int q = a; q <= z; ++q) {
                const double pw = ok[q] ? pow(10.0, 0.1 * (db[q] - m->floor_db)) : 0.0;
                if (q < mid) pl += pw; else ph += pw;
            }
            if (pl > 0 && ph > 0) skew = (float)(10.0 * log10(pl / ph));
        }
        double sw = 0, swc = 0;
        for (int q = a; q <= z; ++q) if (ok[q]) { const double pw = pow(10.0, 0.1 * (db[q] - m->floor_db)); sw += pw; swc += pw * (q + 0.5); }
        const det_t s = { (float)((double)p + 0.5 + fr), (float)a, (float)(z + 1), db[p] - m->floor_db, skew,
                          (float)(sw > 0 ? swc / sw : (double)p + 0.5), (float)sw };
        if (sigmon_is_spur(m, x0 + s.c * hpc, hpc)) { m->spur_hidden++; continue; }   /* the radio's own (SPUR) */
        if (nd < SIGMON_DET_MAX) d[nd++] = s;
        else {                                                  /* keep the strongest */
            int w = 0; for (int k = 1; k < nd; ++k) if (d[k].snr < d[w].snr) w = k;
            if (s.snr > d[w].snr) d[w] = s;
        }
    }

    /* each signal to the entry it overlaps (the nearest), else a new one; two signals on one
     * entry in a frame (a voice in syllables) count once, with the stronger */
    const double tol = hpc > SIGMON_MATCH_HZ ? hpc : SIGMON_MATCH_HZ;
    /* a carrier's steadiness can be judged with the bins' peak (pos) or columns of 60 Hz or less */
    const bool fine = pos != NULL || hpc <= 60.0;
    const double steady_hz = hpc * 0.1 > 25.0 ? hpc * 0.1 : 25.0;
    bool hit[SIGMON_CAP];
    memset(hit, 0, sizeof hit);
    for (int k = 0; k < nd; ++k) {                              /* strongest first */
        int s = k; for (int q = k + 1; q < nd; ++q) if (d[q].snr > d[s].snr) s = q;
        const det_t t = d[s]; d[s] = d[k]; d[k] = t;
    }
    for (int k = 0; k < nd; ++k) {
        const double dhz = x0 + d[k].c * hpc, dlo = x0 + d[k].lo * hpc, dhi = x0 + d[k].hi * hpc, dcen = x0 + d[k].cen * hpc;
        int best = -1; double bd = 0;
        for (int i = 0; i < m->cap; ++i) {
            const sigmon_ent_t *e = &m->e[i];
            if (!(e->flags & SIGMON_USED)) continue;
            const bool fmj = fm_joins(e, dcen, dlo, dhi);          /* a piece of an FM station */
            const double dist = fabs((fmj ? dcen : dhz) - (double)e->hz);
            /* a peak within about a column, or one peak inside the other's edges (a voice's peak
             * moves within its width; two signals side by side each have their peak outside the
             * other). An unconfirmed entry gets no margin on its edges (noise peaks scatter). */
            const double g = e->hits < SIGMON_CONFIRM ? 0.0 : tol;
            const bool over = dist <= tol ||
                              (dhz >= (double)e->lo_hz - g && dhz <= (double)e->hi_hz + g) ||
                              ((double)e->hz >= dlo - g && (double)e->hz <= dhi + g) || fmj;
            if (over && (best < 0 || dist < bd)) { best = i; bd = dist; }
        }
        if (!(best >= 0 && (m->e[best].flags & SIGMON_PIN)) && !in_fmbc(dhz)) {  /* a carrier's sideband? */
            int c = 0;
            for (; c < m->cap; ++c) {
                const sigmon_ent_t *e = &m->e[c];
                /* heard in this frame; in a scan, within the last sweep (a sideband and its carrier can
                 * fall in neighbouring 120 kHz steps: 765.6 beside 774.00 on the radio) */
                const bool now_on = hit[c] || (m->look_ms && now - e->last_ms <= m->look_ms);
                if (c == best || !now_on || state_of(m, e, now) != SM_LIVE || !(m->am || e->car >= SIGMON_STEADY)) continue;
                if (e->snr10 < (int)lrintf((d[k].snr + SIGMON_SB_DB) * 10.0f)) continue;
                const double dd = fabs(dhz - (double)e->hz);
                if (dd <= SIGMON_SB_HZ) break;
                /* MW: wideband stations' audio reaches 9-10 kHz (on the radio, 2026-12-30: 1018.2 and
                 * 1034.1 beside 1026.00, 1233.0 beside 1224.00, as rows of their own). Further out than
                 * 4.5 kHz only for a carrier marked AM, and never a peak on a 9 or 10 kHz channel: that is
                 * the next station's carrier (the bins' peak puts it within a few Hz) */
                const double near = fabs((dhz > (double)e->hz ? dlo : dhi) - (double)e->hz);   /* its near edge: the peak wanders */
                if (fine && (dd <= SIGMON_SB_MW_HZ || near <= SIGMON_SB_MW_HZ) && in_mw(e->hz) && !mw_channel(dhz, 100.0) &&
                    (m->am || sigmon_class(m, c) == SC_AM)) break;
            }
            if (c < m->cap) {                                   /* AM evidence for the carrier: a sideband this side */
                sigmon_ent_t *const ce = &m->e[c];
                const unsigned lo4 = ce->sb & 15u, hi4 = ce->sb >> 4;
                if (dhz < (double)ce->hz) ce->sb = (uint8_t)((hi4 << 4) | (lo4 < 15u ? lo4 + 1u : 15u));
                else ce->sb = (uint8_t)(((hi4 < 15u ? hi4 + 1u : 15u) << 4) | lo4);
                /* joins it: in AM/SAM, or when the carrier is marked AM (by sidebands both sides, its
                 * width, or the MW raster). Not only by sidebands seen both sides: on the radio
                 * (2026-12-30) 1026 kHz was AM by its width, its upper sideband 4 kHz up showed on its
                 * own, and kept a row of its own (1030.0) */
                if (m->am || sigmon_class(m, c) == SC_AM) {
                    const sigmon_ent_t *be = best >= 0 ? &m->e[best] : NULL;   /* a row it had before the carrier was known as AM */
                    const double reach = in_mw(ce->hz) ? SIGMON_SB_MW_HZ : SIGMON_SB_HZ;
                    const double bnear = be ? fabs(((double)be->hz > (double)ce->hz ? (double)be->lo_hz : (double)be->hi_hz) - (double)ce->hz) : 1e9;
                    if (be && (fabs((double)be->hz - (double)ce->hz) <= reach || (in_mw(ce->hz) && bnear <= reach)) && be->best10 + (int)(SIGMON_SB_DB * 10.0f) <= ce->best10 &&
                        !(be->car >= SIGMON_STEADY && in_mw(be->hz) && mw_channel((double)be->hz, 60.0)))   /* never the next station */
                        memset(&m->e[best], 0, sizeof m->e[best]);
                    continue;
                }
            }
        }
        sigmon_ent_t *e;
        if (best >= 0) {
            e = &m->e[best];
            const bool fm = fm_joins(e, dcen, dlo, dhi);
            if (fm) fm_onto(e, dcen, dlo, dhi, d[k].pw);        /* every piece in the frame, not only the first */
            if (hit[best]) continue;
            const double w = 1.0 / (e->hits < 8 ? e->hits + 1 : 8);   /* the mean of the first 8, then 1/8 */
            if (fine) {                                         /* a carrier stays put; a voice's peak wanders */
                const int st = fabs(dhz - (double)e->hz) <= steady_hz ? 255 : 0;
                e->car = (uint8_t)(e->car + (st - (int)e->car) / 4);
                e->flags |= SIGMON_FINE;
            }
            if ((e->hits & 7u) == 7u) {                         /* sideband evidence fades */
                const unsigned lo4 = e->sb & 15u, hi4 = e->sb >> 4;
                e->sb = (uint8_t)(((hi4 ? hi4 - 1u : 0u) << 4) | (lo4 ? lo4 - 1u : 0u));
            }
            if (!fm) {
                e->hz = hz_of(e->hz + (dhz - (double)e->hz) * w);
                e->lo_hz = hz_of(e->lo_hz + (dlo - (double)e->lo_hz) * w);
                e->hi_hz = hz_of(e->hi_hz + (dhi - (double)e->hi_hz) * w);
            }
            if (e->hits < 65535) e->hits++;
        } else {
            e = new_entry(m, now);
            if (!e) continue;
            best = (int)(e - m->e);
            e->flags = SIGMON_USED;
            e->hz = hz_of(dhz); e->lo_hz = hz_of(dlo); e->hi_hz = hz_of(dhi);
            e->first_ms = now; e->hits = 1; e->duty = 160;     /* a steady signal shows LIVE at once */
            e->best10 = -32768;
            if (in_fmbc(dcen) && dhi - dlo >= SIGMON_FM_MIN_HZ) {   /* a piece of a station: its centre */
                e->hz = hz_of(dcen); e->fm_w = d[k].pw; e->fm_wf = (float)(d[k].pw * (dcen - SIGMON_FM_LO_HZ));
            }
        }
        hit[best] = true;
        const int s10 = (int)lrintf(d[k].snr * 10.0f);
        e->snr10 = (int16_t)(s10 > 32767 ? 32767 : s10);
        if (e->snr10 > e->best10) e->best10 = e->snr10;
        if (!isnan(d[k].skew)) {                                /* 0.25 dB, 1/8 of the way a look */
            const int sk = (int)lrintf(d[k].skew * 4.0f), v = e->skew + (sk - e->skew) / 8;
            e->skew = (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v);
        }
        e->last_ms = now;
        e->on_ms += dt;
    }

    /* FM band: rows that have grown to touch are one station's (seen first in pieces): one row */
    {
        uint8_t fi[SIGMON_CAP]; int nf = 0;
        for (int i = 0; i < m->cap; ++i) if ((m->e[i].flags & SIGMON_USED) && in_fmbc((double)m->e[i].hz)) fi[nf++] = (uint8_t)i;
        for (int x = 0; x < nf; ++x)
            for (int y = x + 1; y < nf; ++y) {
                sigmon_ent_t *a = &m->e[fi[x]], *b = &m->e[fi[y]];
                if (!(a->flags & SIGMON_USED) || !(b->flags & SIGMON_USED) || !fm_joins(a, (double)b->hz, (double)b->lo_hz, (double)b->hi_hz)) continue;

                if (b->hits > a->hits && !(a->flags & SIGMON_PIN)) { sigmon_ent_t *t2 = a; a = b; b = t2; }   /* the older row stays */
                if (b->flags & SIGMON_PIN) continue;                    /* never drop a pinned row */
                if (b->fm_w > 0) { a->fm_w = a->fm_w / 0.97f; a->fm_wf = a->fm_wf / 0.97f;   /* both rows' power: no fading here */
                    fm_onto(a, SIGMON_FM_LO_HZ + (double)b->fm_wf / b->fm_w, (double)b->lo_hz, (double)b->hi_hz, b->fm_w); }
                else fm_onto(a, (double)b->hz, (double)b->lo_hz, (double)b->hi_hz, 0.0);
                if (now - b->first_ms > now - a->first_ms) a->first_ms = b->first_ms;   /* the earlier (times wrap) */
                if ((int32_t)(b->last_ms - a->last_ms) > 0) { a->last_ms = b->last_ms; a->snr10 = b->snr10; }
                if (b->best10 > a->best10) a->best10 = b->best10;
                if (b->on_ms > a->on_ms) a->on_ms = b->on_ms;
                if (b->duty > a->duty) a->duty = b->duty;
                memset(b, 0, sizeof *b);
            }
    }

    /* duty for the entries this frame could see (a column with data: not blank, not the LO's;
     * a scan blanks all but its own stretch); unconfirmed ones not heard again go */
    const uint32_t pend = pend_ms(m);
    for (int i = 0; i < m->cap; ++i) {
        sigmon_ent_t *e = &m->e[i];
        if (!(e->flags & SIGMON_USED)) continue;
        if (e->hits < SIGMON_CONFIRM && now - e->first_ms > pend) { memset(e, 0, sizeof *e); continue; }
        const double ec = ((double)e->hz - x0) / hpc;
        if (ec < 0.0 || ec >= (double)n || !ok[(int)ec]) continue;
        e->duty = (uint8_t)(e->duty + ((hit[i] ? 255 : 0) - (int)e->duty) / DUTY_K);
    }
}

sigmon_class_t sigmon_class(const sigmon_t *m, int i)
{
    if (i < 0 || i >= m->cap || !(m->e[i].flags & SIGMON_USED)) return SC_UNKNOWN;
    const sigmon_ent_t *e = &m->e[i];
    const double w = e->hi_hz > e->lo_hz ? (double)(e->hi_hz - e->lo_hz) : 0.0;
    if (in_air((double)e->hz)) {
        /* the airband has no NFM, SSB or CW: a keyed narrow carrier is a voice whose sidebands stayed under
         * the threshold, a wide one with no steady peak two transmitters on one channel (offset carriers),
         * and a scan sees a voice's bursts too few times for the usual looks. A steady narrow carrier is a
         * spur or an idle carrier (on the radio, 2026-12-31: 122878.92 as CW, 131999.0 as NFM 14k) */
        if (w >= SIGMON_AIR_MAX_HZ) return SC_UNKNOWN;
        if (e->hits >= 2 * SIGMON_CONFIRM && (e->flags & SIGMON_FINE) && e->car >= SIGMON_STEADY && w < 2500.0 && e->duty >= 200)
            return SC_CARRIER;
        return SC_AM;
    }
    if (e->hits < 2 * SIGMON_CONFIRM) return SC_UNKNOWN;
    const double left = (double)e->hz - e->lo_hz, right = (double)e->hi_hz - e->hz;
    if (in_fmbc((double)e->hz)) {
        /* the FM broadcast band has no NFM, SSB or CW: a station (wide, its carrier never steady), or a
         * carrier (a silent station, or the radio's own) */
        if (w >= SIGMON_FM_MIN_HZ) return SC_WFM;
        return (e->flags & SIGMON_FINE) && e->car >= SIGMON_STEADY ? SC_CARRIER : SC_UNKNOWN;
    }
    if (w >= SIGMON_WFM_HZ) return SC_WFM;
    if (!(e->flags & SIGMON_FINE)) return SC_UNKNOWN;           /* no fine peak: the width alone says too little */
    if (e->car >= SIGMON_STEADY) {                              /* a carrier */
        if (((e->sb & 15u) >= SIGMON_SB_SEEN && (e->sb >> 4) >= SIGMON_SB_SEEN) ||
            (w >= 2500.0 && left >= 0.3 * w && right >= 0.3 * w)) return SC_AM;   /* sidebands both sides */
        if (w < 2500.0) {                                       /* narrow (its own spread: 3-4 columns at x1) */
            /* The MW broadcast band has no CW: a narrow carrier there is a station whose audio is under
             * the threshold, and fading took it under the threshold now and then, which looked keyed
             * (on the radio, 2026-12-30: 594.00, 636.00, 1269.00 kHz as CW in a scan). On the 9 or 10
             * kHz channels (within 60 Hz) it is AM; off them a carrier. */
            if (in_mw(e->hz)) return mw_channel((double)e->hz, 60.0) ? SC_AM : SC_CARRIER;
            if (in_swbc(e->hz)) return swbc_channel((double)e->hz, 60.0) ? SC_AM : SC_CARRIER;   /* the same on shortwave */
            return e->duty >= 200 ? SC_CARRIER : SC_CW;         /* steady, or keyed */
        }
        return SC_AM;                                           /* a carrier with something beside it */
    }
    if (in_mw(e->hz)) {
        /* the MW broadcast band has no SSB or NFM either: without a steady carrier it is a station whose
         * carrier did not stand out from its audio (a channel inside it: AM), or a piece of a sideband
         * (on the radio, 2026-12-30: 42 rows of SSB/USB/LSB/NFM in a 531-1701 kHz scan, 1466.8 NFM for
         * the 1467 kHz station) */
        const double c9 = ceil((double)e->lo_hz / 9000.0) * 9000.0, c10 = ceil((double)e->lo_hz / 10000.0) * 10000.0;
        return (c9 <= (double)e->hi_hz || c10 <= (double)e->hi_hz) ? SC_AM : SC_UNKNOWN;
    }
    if (in_swbc(e->hz)) {
        /* nor do the shortwave broadcast bands: a 5 kHz channel inside it is AM. Wider than 7 kHz with
         * no carrier is not AM (its carrier is its strongest part) but likely DRM, 10 kHz wide: ? */
        const double c5 = ceil((double)e->lo_hz / 5000.0) * 5000.0;
        return (w < 7000.0 && c5 <= (double)e->hi_hz) ? SC_AM : SC_UNKNOWN;
    }
    if (w >= 6000.0 && w < SIGMON_WFM_HZ / 4) return SC_NFM;    /* no steady carrier, 6-15 kHz */
    if (w >= 1200.0 && w < 4500.0) {                            /* a voice's width */
        if (e->skew >= 6) return SC_USB;                        /* 1.5 dB stronger in its lower half */
        if (e->skew <= -6) return SC_LSB;
        return SC_SSB;
    }
    return SC_UNKNOWN;
}

const char *sigmon_class_name(sigmon_class_t c)
{
    static const char *const N[SC_N] = { "?", "AM", "USB", "LSB", "SSB", "CW", "CAR", "NFM", "WFM" };
    return (unsigned)c < SC_N ? N[c] : "?";
}

int sigmon_count(const sigmon_t *m, uint32_t now, int *live)
{
    int n = 0, l = 0;
    for (int i = 0; i < m->cap; ++i) {
        const sigmon_state_t s = state_of(m, &m->e[i], now);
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
    for (int i = 0; i < m->cap && n < max; ++i) {
        if (state_of(m, &m->e[i], now) <= SM_PENDING) continue;
        int j = n++;                                            /* insertion sort: 256 at most, twice a second */
        while (j > 0 && before(&m->e[i], &m->e[idx[j - 1]], by)) { idx[j] = idx[j - 1]; --j; }
        idx[j] = (uint8_t)i;
    }
    return n;
}

void sigmon_pin(sigmon_t *m, int i, bool on)
{
    if (i < 0 || i >= m->cap || !(m->e[i].flags & SIGMON_USED)) return;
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
    snprintf(b, (size_t)n, " %9s %-3s %5s %4s %4s %4s %-5s", "kHz", "Mod", "BW", "dB", "On", "Seen", "State");
}

void sigmon_line(const sigmon_t *m, int i, uint32_t now, char *b, int n)
{
    if (n > 0) b[0] = 0;
    if (i < 0 || i >= m->cap || !(m->e[i].flags & SIGMON_USED)) return;
    const sigmon_ent_t *e = &m->e[i];
    char fq[16], bw[16], on[8], seen[8];
    /* 10 Hz where it is known that well: narrow views, or a carrier's peak from the bins; 1 GHz up: 100 Hz (9 places) */
    const bool fine = (m->hpc > 0 && m->hpc < 60.0) || ((e->flags & SIGMON_FINE) && e->car >= SIGMON_STEADY);
    if (fine && e->hz < 1000000000u) snprintf(fq, sizeof fq, "%.2f", e->hz / 1000.0);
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
    if (age < live_ms(m)) snprintf(seen, sizeof seen, " now"); else dur(seen, sizeof seen, age);
    const int best = e->best10 > -32768 ? (e->best10 + (e->best10 >= 0 ? 5 : -5)) / 10 : 0;
    snprintf(b, (size_t)n, "%c%9s %-3s %5s %+4d %4s %4s %-5s", (e->flags & SIGMON_PIN) ? '*' : ' ', fq,
             sigmon_class_name(sigmon_class(m, i)), bw, best, on, seen, sigmon_state_name(state_of(m, e, now)));
}
