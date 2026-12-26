/* test_spec_narrow.c — the 20 / 10 / 5 kHz spectrum views (dsp/spec_fft.c
 * spec_fft_columns_narrow) fed as on the radio: 160 kHz I/Q through the 32 kHz tap
 * (dsp/sonde_iq, dial 12 kHz above the LO, gain 4) into its ring.
 * Checks: a tone at the right column; the same level as the 160 kHz view; two tones 40 Hz
 * apart seen as two at 5 kHz (one at 40 kHz); signals outside the view do not fold in. */
#include "spec_fft.h"
#include "sonde_iq.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

#define FS     160000.0
#define SHIFT  12000.0                     /* the dial, Hz above the LO */
#define RING   8192u
static sonde_iq_sample_t g_ring[RING];
static sonde_iq_t g_sq;
static int16_t g_ref[2 * SPEC_FFT_N];      /* the last 2048 frames at 160 kHz, for the reference view */

typedef struct { double off_hz, amp; } tone_t;   /* off: from the dial */

/* run 0.5 s of the tones through the tap; the ring then holds its newest 8192 samples */
static void feed(const tone_t *t, int nt)
{
    sonde_iq_init(&g_sq, g_ring, RING);
    sonde_iq_set_shift(&g_sq, (float)SHIFT);
    sonde_iq_set_iq(&g_sq, 0, 0);
    sonde_iq_enable(&g_sq, 1);
    static int16_t lr[2 * SPEC_FFT_N];
    srand(7);
    for (long n0 = 0; n0 < 40 * SPEC_FFT_N; n0 += SPEC_FFT_N) {
        for (int k = 0; k < SPEC_FFT_N; ++k) {
            double I = 0, Q = 0;
            for (int i = 0; i < nt; ++i) {
                const double ph = 2 * M_PI * (SHIFT + t[i].off_hz) * (double)(n0 + k) / FS;
                I += t[i].amp * cos(ph); Q += t[i].amp * sin(ph);
            }
            I += 1e-5 * ((rand() % 2001) - 1000) / 1000.0; Q += 1e-5 * ((rand() % 2001) - 1000) / 1000.0;
            lr[2 * k] = (int16_t)lrint(Q * 32767); lr[2 * k + 1] = (int16_t)lrint(I * 32767);   /* L = Q, R = I */
        }
        sonde_iq_process(&g_sq, lr, SPEC_FFT_N);
        for (int k = 0; k < 2 * SPEC_FFT_N; ++k) g_ref[k] = lr[k];
    }
    /* the main loop drains the ring; the view reads the newest samples whatever the tail */
}

static uint32_t g_ring_n = RING;             /* the length the view is told: half a ring as well */
static void narrow(int span, float *col)
{
    const uint32_t end = atomic_load(&g_sq.head);
    if (g_ring_n == RING) { spec_fft_columns_narrow((const int16_t *)g_ring, RING, end, span, 4.0f, col); return; }
    static sonde_iq_sample_t half[RING / 2];         /* the newest RING/2, at their places in a RING/2 ring */
    for (uint32_t k = end - RING / 2; k != end; ++k) half[k & (RING / 2 - 1)] = g_ring[k & (RING - 1)];
    spec_fft_columns_narrow((const int16_t *)half, RING / 2, end, span, 4.0f, col);
}

static int peak(const float *c) { int b = 0; for (int i = 1; i < SPEC_COLS; ++i) if (c[i] > c[b]) b = i; return b; }

int main(void)
{
    spec_fft_init();
    static const int SPANS[3] = { 20, 10, 5 };
    float col[SPEC_COLS], ref[SPEC_COLS];
    CHECK(spec_fft_narrow_need(5) <= (int)RING / 2 && spec_fft_narrow_need(20) <= (int)RING / 2, "half a ring is enough");
    for (int s = 0; s < 6; ++s) {
        g_ring_n = s < 3 ? RING : RING / 2;             /* the second time: half a ring (FT8 in the heap) */
        const int span = SPANS[s % 3];
        const float hpc = spec_fft_hz_per_col(span);
        const double off = (114 + 0.5) * hpc;                   /* the middle of a column, 0.3 of the span right */
        const tone_t t = { off, 0.01 };                         /* -40 dBFS: well under the tap's clipping */
        feed(&t, 1);
        narrow(span, col);
        CHECK(fabsf(hpc - span * 1000.0f / SPEC_COLS) < 0.01f, "%d kHz: %.2f Hz a column", span, hpc);
        const int want = SPEC_COLS / 2 + (int)floor(off / hpc), got = peak(col);
        spec_fft_columns(g_ref, 0, 0, 4, (float)SHIFT, ref);    /* the 40 kHz view of the same, centred on the dial */
        const float lref = ref[peak(ref)];
        printf("narrow %2d kHz%s: tone at column %d (want %d), %.1f dBFS (40 kHz view %.1f)\n", span, s < 3 ? "" : " (half ring)", got, want, col[got], lref);
        CHECK(got == want, "%d kHz: the tone at column %d, want %d", span, got, want);
        CHECK(fabsf(col[got] - lref) < 1.0f, "%d kHz: the level %.1f dBFS, the 40 kHz view %.1f", span, col[got], lref);
        int far = 0;                                            /* the floor away from the tone: clean */
        for (int i = 0; i < SPEC_COLS; ++i) if (abs(i - got) > 20 && col[i] > col[got] - 60.0f) ++far;
        CHECK(far == 0, "%d kHz: %d columns within 60 dB of the tone away from it", span, far);
    }
    {   /* resolution: two tones 40 Hz apart, 1 kHz above the dial */
        const tone_t t[2] = { { 1000, 0.01 }, { 1040, 0.01 } };
        feed(t, 2);
        narrow(5, col);
        const float hpc = spec_fft_hz_per_col(5);
        const int a = SPEC_COLS / 2 + (int)floor(1000 / hpc), b = SPEC_COLS / 2 + (int)floor(1040 / hpc);
        float dip = 0;
        for (int i = a + 1; i < b; ++i) if (col[a] - col[i] > dip) dip = col[a] - col[i];
        printf("narrow  5 kHz: tones 40 Hz apart at columns %d and %d, %.1f dB dip between\n", a, b, dip);
        CHECK(dip > 6.0f, "5 kHz: two tones 40 Hz apart seen as two (dip %.1f dB)", dip);
        spec_fft_columns(g_ref, 0, 0, 4, (float)SHIFT, ref);
        const int r = SPEC_COLS / 2 + (int)floor(1000 / spec_fft_hz_per_col(4));
        CHECK(fabsf(ref[r] - ref[r + 1]) < 6.0f || ref[r - 1] < ref[r], "40 kHz: the same two in one or two columns");
    }
    {   /* outside the view: nothing folds in. 5 kHz: a strong tone 14.5 kHz above the dial
         * (halving to 16 kHz would fold it to -1.5 kHz); 20 kHz: one 23 kHz above (the 32 kHz
         * tap would fold it to -9 kHz) */
        const struct { int span; double off, fold; } F[2] = { { 5, 14500, -1500 }, { 20, 23000, -9000 } };
        for (int i = 0; i < 2; ++i) {
            const tone_t t = { F[i].off, 0.05 };                /* -26 dBFS */
            feed(&t, 1);
            narrow(F[i].span, col);
            const float hpc = spec_fft_hz_per_col(F[i].span);
            const int c = SPEC_COLS / 2 + (int)floor(F[i].fold / hpc);
            float l = -200; for (int k = c - 2; k <= c + 2; ++k) if (col[k] > l) l = col[k];
            const float lt = 20.0f * log10f(0.05f);
            printf("narrow %2d kHz: a tone %.1f kHz out, at its fold %.1f dBFS (tone %.1f): %.0f dB down\n",
                   F[i].span, F[i].off / 1000, l, lt, lt - l);
            CHECK(lt - l > 55.0f, "%d kHz: the tone %.1f kHz out folds in only %.0f dB down", F[i].span, F[i].off / 1000, lt - l);
        }
    }
    printf(fails ? "spec_narrow: FAILED\n" : "spec_narrow: OK\n");
    return fails != 0;
}
