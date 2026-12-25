/* test_hop_meas.c — the retune timing measurement on synthetic I/Q: a carrier absent for the first
 * block and a half, then appearing with a decaying frequency error and level ramp; checks the tone
 * search, the appear and settle times, and the final level and frequency. */
#include "hop_meas.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main(void)
{
    const float fs = 160000.0f, f0 = 23456.0f, cpu = 480e6f;
    static int16_t iq[HOP_BLKS * HOP_BLK_N * 2];
    const int N = HOP_BLKS * HOP_BLK_N;
    const int hop = HOP_BLK_N + HOP_BLK_N / 2;       /* tuner write ends here (sample index) */
    const float delay_s = 1.5e-3f, tau = 0.8e-3f;    /* carrier appears 1.5 ms later; errors decay with tau */
    double ph = 0.0; unsigned st = 1;
    for (int swap = 0; swap < 2; ++swap) {
        for (int i = 0; i < N; ++i) {
            float t = (float)(i - hop) / fs - delay_s;
            float a = 0.0f, df = 0.0f;
            if (t >= 0.0f) { a = 8000.0f * (1.0f - 0.5f * expf(-t / tau)); df = 3000.0f * expf(-t / tau); }
            ph += 6.283185307 * (f0 + df) / fs;
            st = st * 1664525u + 1013904223u; float n1 = 30.0f * ((float)(st >> 8) / 16777216.0f - 0.5f);
            st = st * 1664525u + 1013904223u; float n2 = 30.0f * ((float)(st >> 8) / 16777216.0f - 0.5f);
            float I = a * (float)cos(ph) + n1, Q = a * (float)sin(ph) + n2;
            if (swap) { float x = I; I = Q; Q = x; }
            iq[2 * i + 1] = (int16_t)I; iq[2 * i] = (int16_t)Q;    /* R = I, L = Q */
        }
        float f;
        float snr = hop_meas_find_tone(iq + 2 * (N - HOP_BLK_N), HOP_BLK_N, swap, 0, fs, 3000.0f, 75000.0f, &f);
        CHECK(fabsf(f - f0) < 5.0f && snr > 30.0f, "swap %d: tone %.1f Hz (want %.1f), %.1f dB", swap, f, f0, snr);

        static hop_meas_t h;
        hop_meas_arm(&h, f, fs, swap, 0);
        const uint32_t cyc0 = 1000000u;
        for (int b = 0; b < HOP_BLKS; ++b)            /* the ISR runs as each block's last sample arrives */
            hop_meas_block(&h, iq + 2 * b * HOP_BLK_N, HOP_BLK_N, cyc0 + (uint32_t)((float)((b + 1) * HOP_BLK_N) / fs * cpu));
        CHECK(hop_meas_done(&h), "not done");
        hop_result_t r;
        hop_meas_analyse(&h, cyc0 + (uint32_t)((float)hop / fs * cpu), cpu, fs, &r);
        /* frequency within 20 Hz when 3000 e^-t/tau < 20, 4.0 ms after the onset; it is judged over 1 ms
         * ending at each window, which adds about half of that */
        float want_settle = (delay_s + tau * logf(3000.0f / 20.0f) + 0.5e-3f) * 1000.0f;
        printf("swap %d: tone %.1f Hz %.1f dB; appear %.2f ms, settle %.2f ms (expected ~%.2f, ~%.2f), final %.1f dBFS %+.1f Hz, before %.1f dBFS\n",
               swap, f, snr, r.appear_ms, r.settle_ms, delay_s * 1000.0f, want_settle, r.final_db, r.final_hz, r.pre_db);
        /* times are window ends (0.2 ms windows); a carrier still 3 kHz off loses 6 dB more in a window, so it
         * "appears" a window or two after its onset */
        CHECK(r.appear_ms >= delay_s * 1000.0f && r.appear_ms - delay_s * 1000.0f < 0.45f, "appear %.2f", r.appear_ms);
        CHECK(fabsf(r.settle_ms - want_settle) < 0.6f, "settle %.2f", r.settle_ms);
        CHECK(fabsf(r.final_db - 20.0f * log10f(8000.0f / 32767.0f)) < 0.5f && fabsf(r.final_hz) < 3.0f, "final %.2f dB %.2f Hz", r.final_db, r.final_hz);
        CHECK(r.pre_db < r.final_db - 40.0f, "before %.1f", r.pre_db);
    }
    printf(fails ? "test_hop_meas: %d FAILED\n" : "test_hop_meas: all passed\n", fails);
    return fails != 0;
}
