/* ap_hamnoise.c — neural noise reduction around the Cooee NR networks. See ap_hamnoise.h. */
#include "ap_hamnoise.h"
#include <math.h>
#include <string.h>

_Static_assert(CNR_FS == 9600 && AP_HN_HOP * 5 == AP_HN_BLK * 3, "16 kHz block = 9.6 kHz hop");
_Static_assert(AP_HN_HD * 3 >= AP_HN_TAPS && AP_HN_HU * 5 >= AP_HN_TAPS, "polyphase history");
_Static_assert(AP_HN_HD % 4 == 0 && AP_HN_HU % 4 == 0, "dot() takes multiples of 4");
_Static_assert((AP_HN_BLK * 3 + (AP_HN_TAPS - 1) + AP_HN_MDLY * 5) == AP_HN_DELAY * 3, "whole delay");

#define LP_FC        4200.0f        /* prototype cut-off at 48 kHz */
#define LP_BETA      6.0f           /* Kaiser window */

static double bessel_i0(double x)
{
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 40; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-12 * s) break; }
    return s;
}

int ap_hn_init(ap_hn_t *h)
{
    memset(h, 0, sizeof *h);
#if COOEE_CNR
    if (ap_cnr_init(&h->cnr)) return -1;
#endif
    const int L = AP_HN_TAPS;
    const double mid = (L - 1) / 2.0, fc = LP_FC / 48000.0, i0b = bessel_i0(LP_BETA);
    double hp[AP_HN_TAPS], sum = 0.0;
    for (int k = 0; k < L; ++k) {
        double t = k - mid, r = t / mid;
        double s = t == 0.0 ? 2.0 * fc : sin(2.0 * M_PI * fc * t) / (M_PI * t);
        double w = bessel_i0(LP_BETA * sqrt(fmax(0.0, 1.0 - r * r))) / i0b;
        hp[k] = s * w; sum += s * w;
    }
    /* polyphase banks: phase p, tap j multiplies the sample j - (len - 1) back from the
     * newest, so each output is a plain forward dot product */
    for (int p = 0; p < 3; ++p)
        for (int j = 0; j < AP_HN_HD; ++j) {
            int k = p + 3 * (AP_HN_HD - 1 - j);
            h->dn[p][j] = k < L ? (float)(3.0 * hp[k] / sum) : 0.0f;
        }
    for (int p = 0; p < 5; ++p)
        for (int j = 0; j < AP_HN_HU; ++j) {
            int k = p + 5 * (AP_HN_HU - 1 - j);
            h->up[p][j] = k < L ? (float)(5.0 * hp[k] / sum) : 0.0f;
        }
    h->wet = 1.0f;
    h->model = AP_HN_VOICE;
    ap_hn_reset(h);
    return 0;
}

static int use_cnr(const ap_hn_t *h)
{
#if COOEE_CNR
    return h->model != AP_HN_BYPASS;
#else
    (void)h; return 0;
#endif
}

void ap_hn_reset(ap_hn_t *h)
{
#if COOEE_CNR
    ap_cnr_set_net(&h->cnr, h->model == AP_HN_CW ? CNR_CW : CNR_VOICE);
    ap_cnr_reset(&h->cnr);
#endif
    h->pending = 0;
    memset(h->inq, 0, sizeof h->inq); memset(h->outq, 0, sizeof h->outq); h->k = 0;
    memset(h->hd, 0, sizeof h->hd); memset(h->hu, 0, sizeof h->hu);
    memset(h->dry, 0, sizeof h->dry);
}

void ap_hn_set(ap_hn_t *h, ap_hn_model_t model, float wet)
{
    if (model != h->model) { h->model = model; ap_hn_reset(h); }
    h->wet = wet < 0.0f ? 0.0f : (wet > 1.0f ? 1.0f : wet);
}

static float dot(const float *a, const float *b, int n)   /* n a multiple of 4 */
{
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
    for (int i = 0; i < n; i += 4) {
        s0 += a[i] * b[i]; s1 += a[i + 1] * b[i + 1]; s2 += a[i + 2] * b[i + 2]; s3 += a[i + 3] * b[i + 3];
    }
    return (s0 + s1) + (s2 + s3);
}

/* first half of a block: h->inq (AP_HN_BLK at 16 kHz) down to 9.6 kHz into z (AP_HN_HOP), and
 * into the dry line */
static void hn_down(ap_hn_t *h, float *z)
{
    float *buf = h->buf;

    /* 16 -> 9.6 kHz: up 3 (zero stuffing), low-pass at 48 kHz, down 5 */
    memcpy(buf, h->hd, sizeof h->hd);
    memcpy(buf + AP_HN_HD, h->inq, AP_HN_BLK * sizeof(float));
    memcpy(h->hd, buf + AP_HN_BLK, sizeof h->hd);
    for (int m = 0; m < AP_HN_HOP; ++m) {
        int t = 5 * m, p = t % 3;
        z[m] = dot(h->dn[p], buf + AP_HN_HD + (t - p) / 3 - (AP_HN_HD - 1), AP_HN_HD);
        h->dry[AP_HN_MDLY + m] = z[m];
    }
}

/* second half: the network's output y (AP_HN_HOP, AP_HN_MDLY late) mixed with the dry signal,
 * up to 16 kHz into h->outq; y = NULL: the dry signal alone (bypass) */
static void hn_up(ap_hn_t *h, const float *y)
{
    float *ub = h->ub;
    memcpy(ub, h->hu, sizeof h->hu);
    for (int m = 0; m < AP_HN_HOP; ++m) {
        float d = h->dry[m];
        ub[AP_HN_HU + m] = y ? d + h->wet * (y[m] - d) : d;
    }
    memmove(h->dry, h->dry + AP_HN_HOP, AP_HN_MDLY * sizeof(float));
    memcpy(h->hu, ub + AP_HN_HOP, AP_HN_HU * sizeof(float));

    /* 9.6 -> 16 kHz: up 5, low-pass at 48 kHz, down 3 */
    for (int n = 0; n < AP_HN_BLK; ++n) {
        int t = 3 * n, p = t % 5;
        h->outq[n] = dot(h->up[p], ub + AP_HN_HU + (t - p) / 5 - (AP_HN_HU - 1), AP_HN_HU);
    }
}

/* a block boundary: finish the hop started at the last boundary and play it, then start this
 * one; its slices run during the next block (ap_hn_process). Bypass: the dry signal now. */
static void hn_block(ap_hn_t *h)
{
    float z[AP_HN_HOP];
#if COOEE_CNR
    if (use_cnr(h)) {
        if (h->pending) { ap_cnr_work(&h->cnr, CNR_STEPS); hn_up(h, h->cnr.out); }
        hn_down(h, z);
        ap_cnr_begin(&h->cnr, z);
        h->pending = 1;
        return;
    }
#endif
    hn_down(h, z);
    hn_up(h, NULL);
}

int ap_hn_delay(const ap_hn_t *h)
{
    return use_cnr(h) ? AP_HN_DELAY + AP_HN_BLK : AP_HN_DELAY;
}

void ap_hn_process(ap_hn_t *h, float *x, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        float o = h->outq[h->k];
        h->inq[h->k] = x[i];
        x[i] = o;
        if (++h->k == AP_HN_BLK) { hn_block(h); h->k = 0; }
    }
#if COOEE_CNR
    /* the hop's slices, spread so the hop is done by 3/4 of the block */
    if (h->pending) {
        int want = (CNR_STEPS * h->k * 4 + 3 * AP_HN_BLK - 1) / (3 * AP_HN_BLK);
        if (want > CNR_STEPS) want = CNR_STEPS;
        if (want > h->cnr.step) ap_cnr_work(&h->cnr, want - h->cnr.step);
    }
#endif
}
