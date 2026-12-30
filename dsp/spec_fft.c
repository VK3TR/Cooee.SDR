/* spec_fft.c — see spec_fft.h. Uses kiss_fft (BSD, vendored with ft8_lib). */
#include "spec_fft.h"
#include "rx_chain.h"
#include <fft/kiss_fft.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

#ifndef BULK_RAM_SECTION
#define BULK_RAM_SECTION                     /* target: D2 SRAM (".d2_ram") */
#endif
BULK_RAM_SECTION static float s_win[SPEC_FFT_N];
static float s_norm;
BULK_RAM_SECTION static kiss_fft_cpx s_in[SPEC_FFT_N], s_out[SPEC_FFT_N];
BULK_RAM_SECTION static char s_cfg_mem[SPEC_FFT_N * 16 + 512];
static kiss_fft_cfg s_cfg;
/* DC reject: slow power average of bins -SPEC_DC_BINS..+SPEC_DC_BINS+24 (index j + DC_K),
 * the reference bins beyond the hump, and the power gain per hump bin */
#define DC_K   SPEC_DC_BINS
#define DC_REF 24                                 /* reference: bins DC_K+1 .. DC_K+DC_REF each side */
static int   s_dc_on = 1, s_dc_n;
static float s_dc_avg[2 * (DC_K + DC_REF) + 1], s_dc_gain[2 * DC_K + 1];

void spec_fft_dc_reject(int on) { if (!on != !s_dc_on) { s_dc_on = on; s_dc_n = 0; } }
void spec_fft_dc_relearn(void) { s_dc_n = 0; }

static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }

static void dc_learn(void)
{
    const int R = DC_K + DC_REF;
    float a = s_dc_n < 16 ? 1.0f / (float)(s_dc_n + 1) : 1.0f / 16.0f;
    if (s_dc_n < 16) s_dc_n++;
    for (int j = -R; j <= R; ++j) {
        int k = (j + SPEC_FFT_N) % SPEC_FFT_N;
        float p = s_out[k].r * s_out[k].r + s_out[k].i * s_out[k].i;
        s_dc_avg[j + R] += a * (p - s_dc_avg[j + R]);
    }
    float ref[2 * DC_REF];
    for (int i = 0; i < DC_REF; ++i) { ref[i] = s_dc_avg[R - DC_K - 1 - i]; ref[DC_REF + i] = s_dc_avg[R + DC_K + 1 + i]; }
    qsort(ref, 2 * DC_REF, sizeof ref[0], cmpf);
    float floor_p = 0.5f * (ref[DC_REF - 1] + ref[DC_REF]);        /* median: a signal there does not count */
    const float gmin = powf(10.0f, -SPEC_DC_MAX_DB / 10.0f);
    for (int j = -DC_K; j <= DC_K; ++j) {
        /* the hump is symmetric about the LO (bench: +-0.5 dB); a signal sits on one
         * side only, so the lower of the mirror pair is the hump there */
        float a1 = s_dc_avg[j + R], a2 = s_dc_avg[-j + R], avg = a1 < a2 ? a1 : a2;
        float g = avg > floor_p ? floor_p / avg : 1.0f;
        /* a dip instead (the tuner's continuous DC calibration notches about +-150 Hz,
         * bench 2026-12-29): filled from the bin's own average, so a signal in the dip
         * raises that average and is not lifted further */
        if (g >= 1.0f && a1 < floor_p) g = a1 > floor_p * gmin ? floor_p / a1 : 1.0f / gmin;
        s_dc_gain[j + DC_K] = g < gmin ? gmin : g;
    }
}

void spec_fft_init(void)
{
    double sum = 0;
    for (int i = 0; i < SPEC_FFT_N; ++i) {          /* 4-term Blackman-Harris */
        double a = 2 * M_PI * i / (SPEC_FFT_N - 1);
        s_win[i] = (float)(0.35875 - 0.48829 * cos(a) + 0.14128 * cos(2 * a) - 0.01168 * cos(3 * a));
        sum += s_win[i];
    }
    s_norm = (float)(1.0 / sum);                   /* full-scale complex tone -> 0 dBFS */
    size_t len = sizeof s_cfg_mem;
    s_cfg = kiss_fft_alloc(SPEC_FFT_N, 0, s_cfg_mem, &len);
}

float spec_fft_hz_per_col(int zoom)
{
    if (zoom == 20 || zoom == 10 || zoom == 5) return (float)zoom * 1000.0f / SPEC_COLS;
    return (float)RX_FS_IN / zoom / SPEC_COLS;
}

/* ---- narrow views: the 32 kHz I/Q ring around the dial */
#define NARROW_FS   32000.0f
#define HB_TAPS     31                            /* half-band low-pass for 32 -> 16 kHz */
static float s_hb[HB_TAPS];
static int s_hb_ready;
/* 5 kHz: NB5 filtered points (4096 ring samples with the filter), zero-padded to SPEC_FFT_N, so
 * that half a ring (4096) does; their own window, worked out per point (no RAM for a table:
 * D2 is full, and AXI is the decoders' heap; ~16 k cosf a second at 8 frames a second) */
#define NB5 ((2 * SPEC_FFT_N - HB_TAPS + 1) / 2)          /* 2033 */
static float s_norm5;
static float win5(int i)
{
    const float c = cosf(6.2831853f * (float)i / (float)(NB5 - 1));
    return 0.35875f - 0.48829f * c + 0.14128f * (2.0f * c * c - 1.0f) - 0.01168f * (4.0f * c * c * c - 3.0f * c);
}


static void hb_init(void)
{
    /* windowed sinc, cut-off fs/4 (8 kHz at 32 kHz), Blackman: the 5 kHz view's +-2.5 kHz
     * is flat, and what folds into it (13.5-18.5 kHz from the dial) is > 70 dB down */
    double sum = 0;
    for (int k = 0; k < HB_TAPS; ++k) {
        const int m = k - HB_TAPS / 2;
        const double x = m * 0.5 * M_PI, s = m ? sin(x) / x : 1.0;
        const double w = 0.42 - 0.5 * cos(2 * M_PI * k / (HB_TAPS - 1)) + 0.08 * cos(4 * M_PI * k / (HB_TAPS - 1));
        s_hb[k] = (float)(s * w); sum += s_hb[k];
    }
    for (int k = 0; k < HB_TAPS; ++k) s_hb[k] = (float)(s_hb[k] / sum);   /* unity at 0 Hz */
    sum = 0;
    for (int i = 0; i < NB5; ++i) sum += win5(i);
    s_norm5 = (float)(1.0 / sum);
    s_hb_ready = 1;
}

int spec_fft_narrow_need(int span_khz) { return span_khz == 5 ? 2 * (NB5 - 1) + HB_TAPS : SPEC_FFT_N; }

void spec_fft_columns_narrow(const int16_t *ring, uint32_t ring_n, uint32_t end, int span_khz, float gain, float *col_db)
{
    if (!s_hb_ready) hb_init();
    const uint32_t mask = ring_n - 1u;
    const int decim = span_khz == 5 ? 2 : 1;
    const uint32_t start = end - (uint32_t)spec_fft_narrow_need(span_khz);
    const float sc = (decim == 1 ? s_norm : s_norm5) / (32768.0f * gain);
    for (int i = 0; i < SPEC_FFT_N; ++i) {
        float re, im;
        if (decim == 2 && i >= NB5) { s_in[i].r = s_in[i].i = 0.0f; continue; }   /* zero padding */
        if (decim == 1) { const uint32_t j = (start + (uint32_t)i) & mask; re = ring[2 * j]; im = ring[2 * j + 1]; }
        else {
            re = im = 0.0f;
            for (int k = 0; k < HB_TAPS; ++k) {
                const uint32_t j = (start + 2u * (uint32_t)i + (uint32_t)k) & mask;
                re += s_hb[k] * ring[2 * j]; im += s_hb[k] * ring[2 * j + 1];
            }
        }
        const float w = (decim == 1 ? s_win[i] : win5(i)) * sc;
        s_in[i].r = re * w; s_in[i].i = im * w;
    }
    kiss_fft(s_cfg, s_in, s_out);
    const float fs = NARROW_FS / (float)decim, bin_hz = fs / SPEC_FFT_N, hpc = (float)span_khz * 1000.0f / SPEC_COLS;
    for (int c = 0; c < SPEC_COLS; ++c) {
        const float f0 = (float)(c - SPEC_COLS / 2) * hpc;            /* the column's lower edge, Hz from the dial */
        /* the bins whose centre is in the column (a column is always wider than a bin) */
        int b0 = (int)ceilf(f0 / bin_hz), b1 = (int)ceilf((f0 + hpc) / bin_hz);
        if (b1 <= b0) b1 = b0 + 1;
        float pk = 1e-20f;
        for (int b = b0; b < b1; ++b) {
            const int k = (b + SPEC_FFT_N) % SPEC_FFT_N;
            const float p = s_out[k].r * s_out[k].r + s_out[k].i * s_out[k].i;
            if (p > pk) pk = p;
        }
        col_db[c] = 10.0f * log10f(pk);
    }
}

/* n frames (n < SPEC_FFT_N: its own Blackman-Harris window, zero-padded) */
static void fft_block(const int16_t *iq, int n, int iq_swap, int q_invert)
{
    const float sc = 1.0f / 32768.0f;
    float norm = s_norm;
    if (n < SPEC_FFT_N) {
        double sum = 0;
        for (int i = 0; i < n; ++i) { float c = cosf(6.2831853f * (float)i / (float)(n - 1));
            sum += 0.35875f - 0.48829f * c + 0.14128f * (2.0f * c * c - 1.0f) - 0.01168f * (4.0f * c * c * c - 3.0f * c); }
        norm = (float)(1.0 / sum);
    }
    for (int i = 0; i < SPEC_FFT_N; ++i) {
        if (i >= n) { s_in[i].r = s_in[i].i = 0.0f; continue; }
        float w = s_win[i];
        if (n < SPEC_FFT_N) { float c = cosf(6.2831853f * (float)i / (float)(n - 1));
            w = 0.35875f - 0.48829f * c + 0.14128f * (2.0f * c * c - 1.0f) - 0.01168f * (4.0f * c * c * c - 3.0f * c); }
        float q = iq[2 * i] * sc, in = iq[2 * i + 1] * sc;
        if (iq_swap) { float t = q; q = in; in = t; }
        if (q_invert) q = -q;
        s_in[i].r = in * w * norm;
        s_in[i].i = q * w * norm;
    }
    kiss_fft(s_cfg, s_in, s_out);
    if (s_dc_on) dc_learn();
}

/* power in FFT bin b (0 = -80 kHz), the DC hump removed */
static float bin_pow(int b)
{
    int k = (b + SPEC_FFT_N / 2) % SPEC_FFT_N;
    float p = s_out[k].r * s_out[k].r + s_out[k].i * s_out[k].i;
    int j = b - SPEC_FFT_N / 2;
    if (s_dc_on && j >= -DC_K && j <= DC_K) p *= s_dc_gain[j + DC_K];
    return p;
}

void spec_fft_columns_wide(const int16_t *iq, int n, int iq_swap, int q_invert, int segs, float centre_hz, float *col_db)
{
    fft_block(iq, n > SPEC_FFT_N ? SPEC_FFT_N : n, iq_swap, q_invert);
    const float hpc = (float)(segs * SPEC_WIDE_STEP_HZ) / SPEC_COLS, bin_hz = (float)RX_FS_IN / SPEC_FFT_N, half = 0.5f * SPEC_WIDE_STEP_HZ;
    for (int c = 0; c < SPEC_COLS; ++c) {
        float f0 = centre_hz + (float)(c - SPEC_COLS / 2) * hpc;     /* column's lower edge, Hz from this LO */
        if (fabsf(f0 + 0.5f * hpc) > half) continue;
        int b0 = (int)floorf(f0 / bin_hz) + SPEC_FFT_N / 2, b1 = (int)floorf((f0 + hpc) / bin_hz) + SPEC_FFT_N / 2;
        if (b1 <= b0) b1 = b0 + 1;
        if (b0 < 0) b0 = 0;
        if (b1 > SPEC_FFT_N) b1 = SPEC_FFT_N;
        float pk = 1e-20f;
        for (int b = b0; b < b1; ++b) { float p = bin_pow(b); if (p > pk) pk = p; }
        col_db[c] = 10.0f * log10f(pk);
    }
}

void spec_fft_blank_below(float *col_db, double centre_hz, float hz_per_col, double min_hz)
{
    for (int c = 0; c < SPEC_COLS; ++c)
        if (centre_hz + (double)(c - SPEC_COLS / 2) * hz_per_col < min_hz) col_db[c] = SPEC_NO_DATA_DB;
        else break;                                    /* columns rise in frequency */
}

void spec_fft_columns(const int16_t *iq, int iq_swap, int q_invert, int zoom, float centre_hz, float *col_db)
{
    fft_block(iq, SPEC_FFT_N, iq_swap, q_invert);
    if (zoom != 2 && zoom != 4) zoom = 1;
    const int off = (int)lroundf(centre_hz * SPEC_FFT_N / (float)RX_FS_IN);   /* centre, in bins from the LO */
    const int span = SPEC_FFT_N / zoom, first = (SPEC_FFT_N - span) / 2 + off;
    for (int c = 0; c < SPEC_COLS; ++c) {
        int b0 = first + c * span / SPEC_COLS, b1 = first + (c + 1) * span / SPEC_COLS;
        if (b1 <= b0) b1 = b0 + 1;
        if (b0 < 0 || b1 > SPEC_FFT_N) { col_db[c] = SPEC_NO_DATA_DB; continue; }   /* beyond +-80 kHz */
        float pk = 1e-20f;
        for (int b = b0; b < b1; ++b) { float p = bin_pow(b); if (p > pk) pk = p; }
        col_db[c] = 10.0f * log10f(pk);
    }
}

void spec_fft_peak_pos(int zoom, float centre_hz, int8_t *pos)
{
    if (zoom != 2 && zoom != 4) zoom = 1;
    const int off = (int)lroundf(centre_hz * SPEC_FFT_N / (float)RX_FS_IN);
    const int span = SPEC_FFT_N / zoom, first = (SPEC_FFT_N - span) / 2 + off;
    const float cols_per_bin = (float)SPEC_COLS / (float)span;
    for (int c = 0; c < SPEC_COLS; ++c) {
        int b0 = first + c * span / SPEC_COLS, b1 = first + (c + 1) * span / SPEC_COLS;
        if (b1 <= b0) b1 = b0 + 1;
        pos[c] = 0;
        if (b0 < 1 || b1 > SPEC_FFT_N - 1) continue;
        int pb = b0; float pk = bin_pow(b0);
        for (int b = b0 + 1; b < b1; ++b) { const float p = bin_pow(b); if (p > pk) { pk = p; pb = b; } }
        /* the peak between bins: a parabola through the log power of it and its neighbours (the
         * Blackman-Harris main lobe is near Gaussian, for which that is exact) */
        const float y0 = log10f(bin_pow(pb - 1) + 1e-30f), y1 = log10f(pk + 1e-30f), y2 = log10f(bin_pow(pb + 1) + 1e-30f);
        const float q = y0 - 2.0f * y1 + y2;
        float d = q < 0.0f ? 0.5f * (y0 - y2) / q : 0.0f;
        if (d > 0.5f) d = 0.5f;
        if (d < -0.5f) d = -0.5f;
        /* bin b is at (b - first) / span of the view; the column's middle at (c + 0.5) / SPEC_COLS */
        float x = ((float)(pb - first) + d) * cols_per_bin - ((float)c + 0.5f);
        if (x > 1.0f) x = 1.0f;                                    /* its first bin is on its lower edge: */
        if (x < -1.0f) x = -1.0f;                                  /* a peak can be a little past it */
        pos[c] = (int8_t)lroundf(x * 127.0f);
    }
}

void spec_fft_audio_columns(const float *ring, uint32_t ring_n, uint32_t start, float fs_hz, float *col_db)
{
    const int N = SPEC_AUD_N, M = SPEC_FFT_N;
    double sum = 0;
    /* pack: z[m] = x[2m] + j x[2m+1], Blackman-Harris over the N real samples */
    for (int i = 0; i < N; ++i) {
        float c = cosf(2.0f * (float)M_PI * (float)i / (float)(N - 1));
        float w = 0.35875f - 0.48829f * c + 0.14128f * (2.0f * c * c - 1.0f) - 0.01168f * (4.0f * c * c * c - 3.0f * c);
        sum += w;
        float v = ring[(start + (uint32_t)i) & (ring_n - 1u)] * w;
        if (i & 1) s_in[i >> 1].i = v; else s_in[i >> 1].r = v;
    }
    kiss_fft(s_cfg, s_in, s_out);
    const float norm = (float)(2.0 / sum);        /* full-scale real sine -> 0 dBFS */
    const float bin_hz = fs_hz / (float)N, col_hz = SPEC_AUD_SPAN_HZ / (float)SPEC_COLS;
    int kmax = (int)(SPEC_AUD_SPAN_HZ / bin_hz) + 2;
    if (kmax > M / 2) kmax = M / 2;
    BULK_RAM_SECTION static float pw[SPEC_FFT_N / 2 + 1];
    for (int k = 0; k <= kmax; ++k) {
        /* unpack: X[k] = E[k] + W^k O[k], E = (Z[k] + Z*[M-k]) / 2, O = (Z[k] - Z*[M-k]) / 2j */
        kiss_fft_cpx a = s_out[k], b = s_out[(M - k) % M];
        float er = 0.5f * (a.r + b.r), ei = 0.5f * (a.i - b.i);
        float or_ = 0.5f * (a.i + b.i), oi = -0.5f * (a.r - b.r);
        float ph = -2.0f * (float)M_PI * (float)k / (float)N, cr = cosf(ph), ci = sinf(ph);
        float xr = er + cr * or_ - ci * oi, xi = ei + cr * oi + ci * or_;
        pw[k] = (xr * xr + xi * xi) * norm * norm;
    }
    for (int c = 0; c < SPEC_COLS; ++c) {
        int b0 = (int)lroundf((float)c * col_hz / bin_hz), b1 = (int)lroundf((float)(c + 1) * col_hz / bin_hz);
        if (b1 <= b0) b1 = b0 + 1;
        if (b1 > kmax + 1) b1 = kmax + 1;
        float pk = 1e-20f;
        for (int b = b0; b < b1; ++b) if (pw[b] > pk) pk = pw[b];
        col_db[c] = 10.0f * log10f(pk);
    }
}
