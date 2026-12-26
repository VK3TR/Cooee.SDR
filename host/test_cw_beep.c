/* test_cw_beep.c — dsp/cw_beep.c: the AR prosign at 20 wpm as the radio plays it at
 * power-off (160 kHz output, 700 Hz). Checks the element timing (di-dah-di-dah-dit:
 * 60 / 180 ms elements, 60 ms gaps), the pitch, the level, no clicks at the edges,
 * silence after the end, and word / character gaps. */
#include "cw_beep.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

#define FS 160000.0f
#define MAXN (3 * 160000)
static int16_t g_lr[2 * MAXN];

/* render in 320-frame blocks (as the SAI ISR); returns the frames rendered while active */
static int run(cw_beep_t *b)
{
    int n = 0;
    while (n + 320 <= MAXN) {
        for (int i = 0; i < 640; ++i) g_lr[2 * n + i] = 1234;   /* receiver audio, to be replaced */
        if (!cw_beep_render(b, g_lr + 2 * n, 320)) break;
        n += 320;
    }
    return n;
}

/* key-down runs: from the envelope (|x| over a 2 ms window above half the peak) */
static int runs(const int16_t *lr, int n, float amp, double *on_ms, double *off_ms, int max)
{
    const int W = (int)(FS * 0.002f);
    int k = 0, start = -1, last_end = -1;
    for (int i = 0; i + W < n; i += 16) {
        int pk = 0;
        for (int j = i; j < i + W; ++j) { int v = abs(lr[2 * j]); if (v > pk) pk = v; }
        const bool on = pk > amp * 0.5f;
        if (on && start < 0) {
            if (last_end >= 0 && k > 0 && k <= max) off_ms[k - 1] = (i - last_end) * 1000.0 / FS;
            start = i;
        }
        if (!on && start >= 0) { if (k < max) on_ms[k] = (i - start) * 1000.0 / FS; k++; last_end = i; start = -1; }
    }
    return k;
}

int main(void)
{
    static cw_beep_t b;
    const float AMP = 8000.0f;
    CHECK(cw_beep_start(&b, ".-.-.", 20.0f, 700.0f, FS, AMP), "AR starts");
    CHECK(cw_beep_ms(&b, FS) == 840, "AR at 20 wpm: 780 ms + 60 ms silence (%u ms)", cw_beep_ms(&b, FS));
    const int n = run(&b);
    CHECK(!b.active && abs(n - (int)(0.84f * FS)) <= 320, "plays for 840 ms (%.1f ms)", n * 1000.0 / FS);
    double on[8] = { 0 }, off[8] = { 0 };
    const int k = runs(g_lr, n, AMP, on, off, 8);
    printf("AR 20 wpm: %d elements:", k);
    for (int i = 0; i < k && i < 8; ++i) printf(" %.0f", on[i]);
    printf(" ms; gaps");
    for (int i = 0; i + 1 < k && i < 7; ++i) printf(" %.0f", off[i]);
    printf(" ms\n");
    static const double WANT[5] = { 60, 180, 60, 180, 60 };
    CHECK(k == 5, "AR has 5 elements (%d)", k);
    for (int i = 0; i < 5 && i < k; ++i) CHECK(fabs(on[i] - WANT[i]) < 4.0, "element %d: %.1f ms, want %.0f", i, on[i], WANT[i]);
    for (int i = 0; i < 4 && i + 1 < k; ++i) CHECK(fabs(off[i] - 60.0) < 4.0, "gap %d: %.1f ms, want 60", i, off[i]);

    /* level, pitch, clicks: inside the first dah (60 + 60 .. 300 ms) */
    int pk = 0, zc = 0, jump = 0;
    const int a = (int)(0.13f * FS), z = (int)(0.29f * FS);
    for (int i = a; i < z; ++i) {
        if (abs(g_lr[2 * i]) > pk) pk = abs(g_lr[2 * i]);
        if ((g_lr[2 * i] >= 0) != (g_lr[2 * i + 2] >= 0)) zc++;
        CHECK(g_lr[2 * i] == g_lr[2 * i + 1], "both channels the same");
        if (g_lr[2 * i] != g_lr[2 * i + 1]) break;
    }
    const double hz = zc / 2.0 / ((z - a) / FS);
    printf("level %d (want %.0f), pitch %.1f Hz\n", pk, AMP, hz);
    CHECK(abs(pk - (int)AMP) <= 2, "the level (%d)", pk);
    CHECK(fabs(hz - 700.0) < 2.0, "700 Hz (%.1f)", hz);
    /* no clicks: sample to sample never more than a 700 Hz sine at full level steps (2 pi f / fs * A) */
    const int maxstep = (int)(6.2831853 * 700.0 / FS * AMP) + 2;
    for (int i = 1; i < n; ++i) { int d = abs(g_lr[2 * i] - g_lr[2 * i - 2]); if (d > jump) jump = d; }
    printf("largest step %d (a steady tone's %d)\n", jump, maxstep);
    CHECK(jump <= maxstep, "no clicks: largest step %d > %d", jump, maxstep);
    /* the edges rise smoothly: 1 ms into the first dit the envelope is part way up, 5 ms in at the top */
    int e1 = 0, e5 = 0;
    for (int i = 0; i < (int)(0.0010f * FS); ++i) if (abs(g_lr[2 * i]) > e1) e1 = abs(g_lr[2 * i]);
    for (int i = (int)(0.0045f * FS); i < (int)(0.0065f * FS); ++i) if (abs(g_lr[2 * i]) > e5) e5 = abs(g_lr[2 * i]);
    CHECK(e1 < AMP * 0.2f && e5 > AMP * 0.97f, "raised-cosine rise: %d at 1 ms, %d at 5 ms", e1, e5);
    /* after the end: the block's tail is silent and the next blocks are left alone */
    int16_t blk[640];
    for (int i = 0; i < 640; ++i) blk[i] = 1234;
    CHECK(!cw_beep_render(&b, blk, 320) && blk[0] == 1234 && blk[639] == 1234, "after the end: the audio is left alone");
    int tail = 0; for (int i = n - 320; i < n; ++i) tail |= g_lr[2 * i];
    CHECK(tail == 0, "the last block ends silent");

    /* gaps between characters and words: "-- --/-" (M M, word, T) */
    CHECK(cw_beep_start(&b, "-- --/-", 20.0f, 700.0f, FS, AMP), "M M T starts");
    run(&b);
    double on2[8] = { 0 }, off2[8] = { 0 };
    const int k2 = runs(g_lr, (int)(2.5f * FS), AMP, on2, off2, 8);
    CHECK(k2 == 5 && fabs(off2[0] - 60) < 4 && fabs(off2[1] - 180) < 4 && fabs(off2[3] - 420) < 4,
          "gaps: element 60, character 180, word 420 ms (%d elements; %.0f %.0f %.0f %.0f)", k2, off2[0], off2[1], off2[2], off2[3]);
    CHECK(!cw_beep_start(&b, "", 20.0f, 700.0f, FS, AMP) && !b.active, "an empty message plays nothing");
    CHECK(!cw_beep_start(&b, "   /", 20.0f, 700.0f, FS, AMP) && !b.active, "only gaps: nothing");

    printf(fails ? "cw_beep: FAILED\n" : "cw_beep: OK\n");
    return fails != 0;
}
