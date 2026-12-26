/* hop_meas.c — retune timing measurement (see hop_meas.h). */
#include "hop_meas.h"
#include <math.h>
#include <string.h>

static inline void sample(const int16_t *iq, uint32_t i, int swap, int qinv, float *re, float *im)
{
    float I = iq[2 * i + 1], Q = iq[2 * i];
    if (swap) { float t = I; I = Q; Q = t; }
    if (qinv) Q = -Q;
    *re = I; *im = Q;
}

/* |sum x[i] e^{-j 2 pi f i / fs}|^2, by a rotating phasor (renormalised every 256 samples) */
static float dft_pow(const int16_t *iq, int n, int swap, int qinv, float fs, float f)
{
    const float w = -6.2831853f * f / fs;
    const float cr = cosf(w), ci = sinf(w);
    float pr = 1.0f, pi = 0.0f, ar = 0.0f, ai = 0.0f;
    for (int i = 0; i < n; ++i) {
        float re, im; sample(iq, (uint32_t)i, swap, qinv, &re, &im);
        ar += re * pr - im * pi; ai += re * pi + im * pr;
        float t = pr * cr - pi * ci; pi = pr * ci + pi * cr; pr = t;
        if ((i & 255) == 255) { float m = 1.0f / sqrtf(pr * pr + pi * pi); pr *= m; pi *= m; }
    }
    return ar * ar + ai * ai;
}

float hop_meas_find_tone(const int16_t *iq, int n, int iq_swap, int q_invert, float fs, float min_hz, float max_hz, float *f_hz)
{
    const float step = fs / (float)n;
    int nb = 0, hist[200] = { 0 };                                  /* bins' levels in 1 dB steps, for the median */
    float best = -1.0f, bf = 0.0f;
    for (float f = -max_hz; f <= max_hz; f += step) {
        if (fabsf(f) < min_hz) continue;
        float p = dft_pow(iq, n, iq_swap, q_invert, fs, f);
        int d = (int)(10.0f * log10f(p + 1e-9f) + 0.5f);
        hist[d < 0 ? 0 : d > 199 ? 199 : d]++; nb++;
        if (p > best) { best = p; bf = f; }
    }
    for (float f = bf - step; f <= bf + step; f += 2.0f) {          /* refine */
        float p = dft_pow(iq, n, iq_swap, q_invert, fs, f);
        if (p > best) { best = p; *f_hz = f; }
    }
    if (best <= 0.0f) { *f_hz = 0.0f; return 0.0f; }
    if (fabsf(*f_hz - bf) > step) *f_hz = bf;
    int acc = 0, med = 0;
    for (med = 0; med < 200; ++med) { acc += hist[med]; if (2 * acc >= nb) break; }
    return 10.0f * log10f(best + 1e-9f) - (float)med;
}

void hop_meas_arm(hop_meas_t *h, float f_hz, float fs, int iq_swap, int q_invert)
{
    h->armed = false;
    memset(h->w_re, 0, sizeof h->w_re); memset(h->w_im, 0, sizeof h->w_im);
    const float w = -6.2831853f * f_hz / fs;
    h->rot_re = cosf(w); h->rot_im = sinf(w);
    h->ph_re = 1.0f; h->ph_im = 0.0f;
    h->iq_swap = iq_swap; h->q_invert = q_invert;
    h->nblk = 0;
    h->armed = true;
}

void hop_meas_block(hop_meas_t *h, const int16_t *iq, uint32_t frames, uint32_t cyc)
{
    if (!h->armed || h->nblk < 0 || h->nblk >= HOP_BLKS || frames != HOP_BLK_N) return;
    int b = h->nblk;
    float pr = h->ph_re, pi = h->ph_im;
    const float cr = h->rot_re, ci = h->rot_im;
    for (uint32_t w0 = 0; w0 < frames; w0 += HOP_WIN) {
        float ar = 0.0f, ai = 0.0f;
        for (uint32_t i = w0; i < w0 + HOP_WIN; ++i) {
            float re, im; sample(iq, i, h->iq_swap, h->q_invert, &re, &im);
            ar += re * pr - im * pi; ai += re * pi + im * pr;
            float t = pr * cr - pi * ci; pi = pr * ci + pi * cr; pr = t;
        }
        float m = 1.0f / sqrtf(pr * pr + pi * pi); pr *= m; pi *= m;
        int k = b * (HOP_BLK_N / HOP_WIN) + (int)(w0 / HOP_WIN);
        h->w_re[k] = ar; h->w_im[k] = ai;
    }
    h->ph_re = pr; h->ph_im = pi;
    h->blk_cyc[b] = cyc;
    h->nblk = b + 1;
    if (h->nblk >= HOP_BLKS) h->armed = false;
}

bool hop_meas_done(const hop_meas_t *h) { return h->nblk >= HOP_BLKS; }

/* window k: level in dBFS (of a full-scale carrier), frequency from the phase step since window k-1,
 * and the time its last sample arrived (ms from cyc_hop; block b's last sample arrives at blk_cyc[b]) */
static float win_db(const hop_meas_t *h, int k)
{
    const float full = 32767.0f * HOP_WIN;
    return 10.0f * log10f((h->w_re[k] * h->w_re[k] + h->w_im[k] * h->w_im[k]) / (full * full) + 1e-15f);
}
/* frequency over the HOP_HZ_WINS windows ending at k (phase change from window k - HOP_HZ_WINS): one
 * 0.2 ms window shows ~20 Hz of phase jitter between a generator and the LO even when settled */
#define HOP_HZ_WINS 5
static float win_hz(const hop_meas_t *h, int k, float fs)
{
    int j = k - HOP_HZ_WINS;
    if (j < 0) return 0.0f;
    float re = h->w_re[k] * h->w_re[j] + h->w_im[k] * h->w_im[j];
    float im = h->w_im[k] * h->w_re[j] - h->w_re[k] * h->w_im[j];
    return atan2f(im, re) / 6.2831853f * fs / (HOP_HZ_WINS * HOP_WIN);
}
static float win_ms(const hop_meas_t *h, int k, uint32_t cyc_hop, float cpu_hz, float fs)
{
    const int per = HOP_BLK_N / HOP_WIN, b = k / per;
    float within = (float)((k % per + 1) * HOP_WIN - HOP_BLK_N) / fs;   /* <= 0: before the block's end */
    return ((float)(int32_t)(h->blk_cyc[b] - cyc_hop) / cpu_hz + within) * 1000.0f;
}

void hop_meas_window(const hop_meas_t *h, int k, uint32_t cyc_hop, float cpu_hz, float fs, float *ms, float *db, float *hz)
{
    *ms = win_ms(h, k, cyc_hop, cpu_hz, fs); *db = win_db(h, k); *hz = win_hz(h, k, fs);
}

void hop_meas_analyse(const hop_meas_t *h, uint32_t cyc_hop, float cpu_hz, float fs, hop_result_t *r)
{
    const int W = HOP_WINS, per = HOP_BLK_N / HOP_WIN;
    float fp = 0.0f, fh = 0.0f, pp = 0.0f;                          /* final: the mean over the last block */
    for (int k = W - per; k < W; ++k) { fp += powf(10.0f, win_db(h, k) / 10.0f); fh += win_hz(h, k, fs); }
    r->final_db = 10.0f * log10f(fp / per + 1e-15f); r->final_hz = fh / per;
    for (int k = 0; k < per; ++k) pp += powf(10.0f, win_db(h, k) / 10.0f);
    r->pre_db = 10.0f * log10f(pp / per + 1e-15f);
    r->appear_ms = r->settle_ms = -1.0f;
    for (int k = W - 1; k >= 0; --k) {                              /* walk back while the condition holds */
        if (win_db(h, k) > r->final_db - 10.0f) r->appear_ms = win_ms(h, k, cyc_hop, cpu_hz, fs); else break;
    }
    for (int k = W - 1; k >= HOP_HZ_WINS; --k) {
        if (fabsf(win_db(h, k) - r->final_db) <= 1.0f && fabsf(win_hz(h, k, fs) - r->final_hz) <= 20.0f)
            r->settle_ms = win_ms(h, k, cyc_hop, cpu_hz, fs);
        else break;
    }
}
