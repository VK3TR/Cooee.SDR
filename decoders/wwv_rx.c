/* wwv_rx.c — see wwv_rx.h */
#include "wwv_rx.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* the second's windows (ms after it begins): high for all but the hole, high for a 1 or a
 * marker, high for a marker, low */
static const int W0[4] = { 50, 260, 560, 840 }, W1[4] = { 180, 460, 760, 990 };

void wwv_rx_init(wwv_rx_t *r, wwv_time_fn on_time, wwv_text_fn on_text, void *ctx)
{
    memset(r, 0, sizeof *r);
    r->on_time = on_time; r->on_text = on_text; r->ctx = ctx;
    /* low-pass at 4 kHz: +-300 Hz (the carrier and the 100 Hz sidebands, with room for a
     * dial a little off), Blackman-windowed sinc; its gain is 1 at 0 Hz */
    const int N = WWV_FIR;
    double sum = 0;
    for (int i = 0; i < N; ++i) {
        double m = i - (N - 1) / 2.0, x = 2.0 * 360.0 / 4000.0;
        double h = m == 0 ? x : sin(M_PI * x * m) / (M_PI * m);
        h *= 0.42 - 0.5 * cos(2 * M_PI * i / (N - 1)) + 0.08 * cos(4 * M_PI * i / (N - 1));
        r->fir_h[i] = (float)h; sum += h;
    }
    for (int i = 0; i < N; ++i) r->fir_h[i] = (float)(r->fir_h[i] / sum);
    r->edge = -1; r->edge_try = -1; r->last_rel = -1;
}

void wwv_rx_clock_stepped(wwv_rx_t *r)
{
    memset(r->prof, 0, sizeof r->prof);
    r->prof_n = 0; r->edge = -1; r->edge_try = -1; r->edge_try_n = 0; r->lock_n = 0;
    r->last_rel = -1;
    memset(r->w_sum, 0, sizeof r->w_sum); memset(r->w_n, 0, sizeof r->w_n);
}

int wwv_rx_state(const wwv_rx_t *r) { return r->edge < 0 ? 0 : r->trusted ? 2 : 1; }

/* days since 1970-01-01 (proleptic Gregorian, Howard Hinnant's algorithm) */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static void text(wwv_rx_t *r, const char *line, const char *key) { if (r->on_text) r->on_text(line, key, r->ctx); }

/* frame second i (-1 = the previous frame's P0, 0 .. 58), the newest symbol being second 58 */
static char fsym(const wwv_rx_t *r, int i) { return r->sym[(r->nsym - 59 + i) & 63]; }

static int bcd(const wwv_rx_t *r, const int *sec, const int *w, int n)
{
    int v = 0;
    for (int k = 0; k < n; ++k) if (fsym(r, sec[k]) == '1') v += w[k];
    return v;
}

/* a frame ends with the newest symbol: check it, decode it, report it */
static void try_frame(wwv_rx_t *r)
{
    if (r->nsym < 60 || fsym(r, -1) != 'P' || fsym(r, 0) != 'H') return;
    for (int p = 9; p <= 49; p += 10) if (fsym(r, p) != 'P') return;
    static const int RES[] = { 1, 8, 14, 18, 24, 27, 28, 34, 42, 43, 44, 45, 46, 47, 48 };
    for (int i = 1; i <= 58; ++i) {
        char c = fsym(r, i);
        if (i % 10 == 9) continue;
        if (c != '0' && c != '1') return;
    }
    for (size_t k = 0; k < sizeof RES / sizeof RES[0]; ++k) if (fsym(r, RES[k]) != '0') return;
    static const int W4[] = { 1, 2, 4, 8 }, W3[] = { 10, 20, 40 }, W2[] = { 10, 20 }, WD[] = { 100, 200 }, W4T[] = { 10, 20, 40, 80 };
    static const int S_YU[] = { 4, 5, 6, 7 }, S_MU[] = { 10, 11, 12, 13 }, S_MT[] = { 15, 16, 17 }, S_HU[] = { 20, 21, 22, 23 },
                     S_HT[] = { 25, 26 }, S_DU[] = { 30, 31, 32, 33 }, S_DT[] = { 35, 36, 37, 38 }, S_DH[] = { 40, 41 },
                     S_YT[] = { 51, 52, 53, 54 }, S_UT[] = { 56, 57, 58 };
    int yu = bcd(r, S_YU, W4, 4), yt = bcd(r, S_YT, W4T, 4) / 10;
    int mu = bcd(r, S_MU, W4, 4), mt = bcd(r, S_MT, W3, 3) / 10;
    int hu = bcd(r, S_HU, W4, 4), ht = bcd(r, S_HT, W2, 2) / 10;
    int du = bcd(r, S_DU, W4, 4), dt = bcd(r, S_DT, W4T, 4) / 10, dh = bcd(r, S_DH, WD, 2) / 100;
    if (yu > 9 || yt > 9 || mu > 9 || mt > 5 || hu > 9 || du > 9 || dt > 9) return;
    wwv_time_t t;
    memset(&t, 0, sizeof t);
    t.year = 2000 + yt * 10 + yu;
    t.minute = mt * 10 + mu; t.hour = ht * 10 + hu; t.doy = dh * 100 + dt * 10 + du;
    const bool leap = t.year % 4 == 0;                       /* 2000 .. 2099 */
    if (t.hour > 23 || t.doy < 1 || t.doy > (leap ? 366 : 365)) return;
    static const int W1_[] = { 1, 2, 4 };
    t.dut1_ds = bcd(r, S_UT, W1_, 3) * (fsym(r, 50) == '1' ? 1 : -1);
    t.dst_now = fsym(r, 2) == '1'; t.dst_end_of_day = fsym(r, 55) == '1'; t.leap_warning = fsym(r, 3) == '1';
    t.utc_ms = ((days_from_civil(t.year, 1, 1) + t.doy - 1) * 86400LL + t.hour * 3600LL + t.minute * 60LL) * 1000LL;
    const int64_t start = r->sym_start[(r->nsym - 59) & 63];
    t.offset_ms = start - t.utc_ms;
    const uint32_t sec0 = r->sec_count - 59;                 /* the symbol count at second 0 */
    r->frames++;
    /* two frames agree when their times differ by the seconds counted between them: this
     * holds however our clock was corrected meanwhile */
    bool agree = r->have_prev && sec0 != r->prev_sec0 && sec0 - r->prev_sec0 <= 1800u &&
                 t.utc_ms - r->prev.utc_ms == (int64_t)(sec0 - r->prev_sec0) * 1000;
    r->prev = t; r->prev_sec0 = sec0; r->have_prev = true;
    char line[96];
    snprintf(line, sizeof line, "%02d:%02d UTC %d day %d  DUT1 %+.1f s  clock %+lld ms%s", t.hour, t.minute, t.year, t.doy,
             t.dut1_ds / 10.0, (long long)t.offset_ms, agree ? "" : "  (check)");
    text(r, line, NULL);
    if (!agree) return;
    r->trusted = true;
    if (r->on_time) r->on_time(&t, r->ctx);
}

static void end_second(wwv_rx_t *r, int64_t start_ms)
{
    float m[4];
    for (int k = 0; k < 4; ++k) m[k] = r->w_n[k] ? (float)(r->w_sum[k] / r->w_n[k]) : 0;
    const bool full = r->w_n[0] > 100 && r->w_n[3] > 100;    /* the second was seen (not a gap) */
    memset(r->w_sum, 0, sizeof r->w_sum); memset(r->w_n, 0, sizeof r->w_n);
    const float d = m[0] - m[3];
    char c = '?';
    if (full) {
        /* the usual step from the pulse to the reduced level: 59 seconds in 60 have one, so it
         * follows every second (one big early second, a burst or a fade, must not leave it so
         * high that every later second reads as the hole) */
        if (r->contrast <= 0 && d > 0) r->contrast = d;
        const float ref = r->contrast;
        r->contrast += 0.1f * ((d > 0 ? d : 0) - r->contrast);
        if (d < 0.35f * ref) c = 'H';
        else {
            const float thr = m[3] + 0.5f * d, marg = 0.15f * d;
            const bool a = m[1] > thr, b = m[2] > thr;
            if (fabsf(m[1] - thr) < marg || fabsf(m[2] - thr) < marg || (b && !a)) c = '?';
            else c = a ? (b ? 'P' : '1') : '0';
        }
    }
    r->sym[r->nsym & 63] = c;
    r->sym_start[r->nsym & 63] = start_ms;
    r->nsym++; r->sec_count++;
    /* the line that builds through the minute: the symbols since the last hole */
    char line[72]; int n = 0;
    int from = 0;
    for (int k = 1; k <= 60 && k <= r->nsym; ++k) if (r->sym[(r->nsym - k) & 63] == 'H') { from = k; break; }
    if (!from) from = r->nsym < 50 ? r->nsym : 50;
    n = snprintf(line, sizeof line, "bits: ");
    for (int k = from; k >= 1 && n < (int)sizeof line - 1; --k) line[n++] = r->sym[(r->nsym - k) & 63];
    line[n] = 0;
    text(r, line, "bits:");
    try_frame(r);
}

/* once a second: where in our second the subcarrier rises (the edge of the profile) */
static void find_edge(wwv_rx_t *r)
{
    if (r->prof_n < 4) return;
    float *cs = r->cs;
    cs[0] = 0;
    for (int i = 0; i < 1000; ++i) cs[i + 1] = cs[i] + r->prof[i];
    #define CSUM(a, b) (((b) <= 1000 ? cs[(b)] : cs[1000] + cs[(b) - 1000]) - cs[(a)])   /* bins [a, b), a < 1000 */
    float best = -1e30f; int at = -1;
    for (int p = 0; p < 1000; ++p) {
        int a = p + 5, lo0 = (p - 125 + 1000) % 1000;
        float hi = CSUM(a % 1000, a % 1000 + 120) / 120.0f;
        float lo = CSUM(lo0, lo0 + 120) / 120.0f;
        float sc = hi - lo;
        if (sc > best) { best = sc; at = p; }
    }
    #undef CSUM
    /* a clear edge: the step stands well above the profile's mean level (noise folds to a
     * flat profile with ripples of a few tenths of it), and it holds still for seconds */
    const float pm = cs[1000] / 1000.0f;
    if (best < 0.5f * pm || best < 0.02f) {                  /* no clear edge */
        if (r->edge >= 0 && ++r->edge_try_n > 20) wwv_rx_clock_stepped(r);   /* lost for 20 s: search again */
        return;
    }
    int dist = r->edge >= 0 ? (at - r->edge + 1500) % 1000 - 500 : 9999;
    if (r->edge >= 0 && dist >= -15 && dist <= 15) {         /* holding: follow it */
        r->edge = at; r->lock_n++; r->edge_try_n = 0;
        return;
    }
    int dt = r->edge_try >= 0 ? (at - r->edge_try + 1500) % 1000 - 500 : 9999;
    if (dt >= -4 && dt <= 4) r->edge_try_n++; else { r->edge_try = at; r->edge_try_n = 1; }
    if (r->edge_try_n >= (r->edge < 0 ? 4 : 8)) {           /* a new edge held: lock (or move) */
        r->edge = r->edge_try; r->edge_try = -1; r->edge_try_n = 0; r->lock_n = 0;
        r->last_rel = -1;
        memset(r->w_sum, 0, sizeof r->w_sum); memset(r->w_n, 0, sizeof r->w_n);
        text(r, "seconds locked", NULL);
    }
}

/* one 1 kHz sample of the subcarrier level s at our clock t_ms */
static void sample_1k(wwv_rx_t *r, float s, double t_ms)
{
    const int64_t ms = (int64_t)floor(t_ms);
    const int bin = (int)(((ms % 1000) + 1000) % 1000);
    if (bin < (int)(((r->last_ms % 1000) + 1000) % 1000) || ms - r->last_ms > 900) {   /* a new second of our clock */
        if (r->prof_n < 8) r->prof_n++;
        find_edge(r);
    }
    r->last_ms = ms;
    r->prof[bin] += (s - r->prof[bin]) / (float)(r->prof_n < 1 ? 1 : r->prof_n);
    if (r->edge < 0) return;
    const int rel = (int)(((ms - r->edge + 30) % 1000 + 1000) % 1000);
    /* a new second has begun: the one that ended started 1 s before it (our clock, less the
     * chain's delay) */
    if (r->last_rel >= 0 && rel < r->last_rel) end_second(r, (int64_t)llround((double)(ms - rel) - 1000.0 - WWV_DELAY_MS));
    if (r->last_rel < 0 && rel > 40) { r->last_rel = rel; return; }   /* wait for the next second's start */
    r->last_rel = rel;
    for (int k = 0; k < 4; ++k) if (rel >= W0[k] && rel < W1[k]) { r->w_sum[k] += s; r->w_n[k]++; }
}

void wwv_rx_push(wwv_rx_t *r, const int16_t *iq, size_t n, double t0_ms)
{
    static const float C10[10] = { 1, 0.809017f, 0.309017f, -0.309017f, -0.809017f, -1, -0.809017f, -0.309017f, 0.309017f, 0.809017f };
    static const float S10[10] = { 0, 0.587785f, 0.951057f, 0.951057f, 0.587785f, 0, -0.587785f, -0.951057f, -0.951057f, -0.587785f };
    const double dt = 1000.0 / WWV_FS_IN;
    for (size_t i = 0; i < n; ++i) {
        const int32_t x[2] = { iq[2 * i], iq[2 * i + 1] };
        for (int c = 0; c < 2; ++c) { r->ci1[c] += x[c]; r->ci2[c] += r->ci1[c]; }
        if (++r->cphase < 8) continue;
        r->cphase = 0;
        float y[2];
        for (int c = 0; c < 2; ++c) {                        /* combs (modular int32 arithmetic) */
            int32_t a = (int32_t)((uint32_t)r->ci2[c] - (uint32_t)r->cc1[c]); r->cc1[c] = r->ci2[c];
            int32_t b = (int32_t)((uint32_t)a - (uint32_t)r->cc2[c]); r->cc2[c] = a;
            y[c] = b / (64.0f * 32768.0f);
        }
        /* 4 kHz: FIR history (duplicated), an output every 4th */
        r->fh_i[r->fpos] = r->fh_i[r->fpos + WWV_FIR] = y[0];
        r->fh_q[r->fpos] = r->fh_q[r->fpos + WWV_FIR] = y[1];
        r->fpos = (r->fpos + 1) % WWV_FIR;
        if (++r->fphase < 4) continue;
        r->fphase = 0;
        float zi = 0, zq = 0;
        const float *hi = r->fh_i + r->fpos, *hq = r->fh_q + r->fpos;
        for (int k = 0; k < WWV_FIR; ++k) { zi += r->fir_h[k] * hi[k]; zq += r->fir_h[k] * hq[k]; }
        const float e = sqrtf(zi * zi + zq * zq);
        r->env_avg += (e - r->env_avg) * (r->env_avg > 0 && r->prof_n > 2 ? 0.0005f : 0.01f);
        /* the 100 Hz subcarrier: mix to 0 Hz, a 10 ms box (nulls 100 Hz multiples: the
         * carrier's own LO product, the 500 and 600 Hz tones), then 20 ms */
        r->b1i[r->b1p] = e * C10[r->lo_k]; r->b1q[r->b1p] = e * S10[r->lo_k];
        r->lo_k = (r->lo_k + 1) % 10; r->b1p = (r->b1p + 1) % 10;
        float ai = 0, aq = 0;                                /* summed afresh: no drift over hours */
        for (int k = 0; k < 10; ++k) { ai += r->b1i[k]; aq += r->b1q[k]; }
        r->b2i[r->b2p] = ai / 10; r->b2q[r->b2p] = aq / 10; r->b2p = (r->b2p + 1) % 20;
        float si = 0, sq = 0;
        for (int k = 0; k < 20; ++k) { si += r->b2i[k]; sq += r->b2q[k]; }
        const float amp = 2.0f * sqrtf(si * si + sq * sq) / 20.0f;
        sample_1k(r, r->env_avg > 1e-9f ? amp / r->env_avg : 0, t0_ms + (double)i * dt);
    }
}
