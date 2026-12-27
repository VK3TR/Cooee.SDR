/* test_ftx_hold.c — the FT8 feed while a decode runs late (FreeRTOS port).
 *
 * In the firmware the stream task feeds the decoder from the 2 s audio ring every 4 ms, and the
 * decode task decodes a captured slot meanwhile, taking up to about 1.8 s from 14.0 s into the slot.
 * This test runs the same timing on the host: audio arrives continuously, the decode runs only
 * 1.8 s after the slot was captured, and the feeder either
 *   - holds the audio while ftx_rx_wants_audio() is false and catches up afterwards (the firmware), or
 *   - keeps pushing (the port before this fix: the decoder drops that audio).
 * With the hold, the next slot's capture starts on time (late_ms 0) and a signal that starts early in
 * it (DT -0.3 s) decodes. Without it, the capture starts about 0.8 s late, padded with silence.
 */
#include "ftx_rx.h"

#include <ft8/message.h>
#include <ft8/encode.h>
#include <ft8/constants.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS        16000
#define CHUNK     64                 /* 4 ms, the stream task's poll */
#define DECODE_MS 1800               /* the decode's length, as the firmware's FT8 budget */
#define RING      (2050 * FS / 1000) /* the decoder audio ring: 2.05 s */

static bool dummy_lookup(ftx_callsign_hash_type_t t, uint32_t h, char *c) { (void)t; (void)h; c[0] = 0; return false; }
static void dummy_save(const char *c, uint32_t h) { (void)c; (void)h; }
static ftx_callsign_hash_interface_t hif = { dummy_lookup, dummy_save };

static double gauss(void)
{
    double u1 = (rand() + 1.0) / (RAND_MAX + 2.0), u2 = (rand() + 1.0) / (RAND_MAX + 2.0);
    return sqrt(-2.0 * log(u1)) * cos(2 * M_PI * u2);
}

typedef struct { int n; char text[8][48]; } results_t;   /* ftx_decode_t text fits */
static void on_decode(const ftx_decode_t *d, void *u)
{
    results_t *r = u;
    if (r->n < 8) snprintf(r->text[r->n++], sizeof r->text[0], "%s", d->text);
}

/* returns the second slot's late_ms; *hit: its signal decoded */
static const ftx_rx_opts_t *g_opts;
static uint32_t s_fake_ms;              /* test_deadline's clock */
static uint32_t s_last_checks;
static int run(bool hold, bool *hit)
{
    const char *msg_text = "CQ K1ABC FN42";
    const double lead = 0.3, slot = 15.0, dt = -0.3, f0 = 1200.0;
    const long n = (long)((lead + 2 * slot + 2.5) * FS);   /* room for the second decode, 1.8 s after 29.3 s */
    float *a = malloc(sizeof(float) * (size_t)n);
    srand(7);
    for (long k = 0; k < n; ++k) a[k] = (float)(0.02 * gauss());
    ftx_message_t msg;
    if (ftx_message_encode(&msg, &hif, msg_text) != FTX_MESSAGE_RC_OK) { printf("encode failed\n"); exit(1); }
    uint8_t tones[FT8_NN];
    ft8_encode(msg.payload, tones);
    /* the second slot only: plain FSK (phase-continuous), about -10 dB in 2500 Hz */
    const long start = (long)((lead + slot + 0.5 + dt) * FS), sps = (long)(FT8_SYMBOL_PERIOD * FS);
    double ph = 0;
    for (int s = 0; s < FT8_NN; ++s)
        for (long j = 0; j < sps; ++j) {
            ph += 2 * M_PI * (f0 + tones[s] * 6.25) / FS;
            a[start + s * sps + j] += (float)(0.02 * 0.57 * sin(ph));
        }

    if (!ftx_rx_start(FTX_RX_FT8, FS, 200.0f, 3000.0f)) { printf("ftx_rx_start failed\n"); exit(1); }
    if (g_opts) ftx_rx_set_opts(g_opts);
    const int64_t slot0_ms = 1000LL * 15000;        /* an arbitrary slot boundary */
    const int64_t first_ms = slot0_ms - (int64_t)(lead * 1000);
    results_t res = { 0 };
    long rd = 0, decode_at = -1;
    int late = -1, slots = 0;
    for (long w = CHUNK; w <= n; w += CHUNK) {      /* w: samples the interrupt has written so far */
        if (decode_at >= 0 && w >= decode_at) {     /* the decode task finishes */
            res.n = 0;
            const uint32_t c0 = s_fake_ms;
            ftx_rx_decode(on_decode, &res, -30.0f);
            s_last_checks = (s_fake_ms - c0) / 10u;
            ftx_rx_stats_t st; ftx_rx_last_stats(&st);
            if (++slots == 2) { late = st.late_ms; *hit = res.n > 0 && !strcmp(res.text[0], msg_text); }
            decode_at = -1;
        }
        if (w - rd > RING) { printf("FAIL: the ring overran (%ld samples behind)\n", w - rd); exit(1); }
        while (rd < w && (!hold || ftx_rx_wants_audio())) {   /* the stream task's pass */
            const long m = w - rd < CHUNK ? w - rd : CHUNK;
            ftx_rx_push(a + rd, (size_t)m, first_ms + rd * 1000 / FS);
            rd += m;
            if (decode_at < 0 && ftx_rx_decode_pending()) decode_at = w + (long)DECODE_MS * FS / 1000;
        }
    }
    ftx_rx_stop();
    free(a);
    return late;
}

/* the hard deadline: with a clock that moves 10 ms at every check, the decode must end within a
 * check or two of the deadline, also in the first pass */
static uint32_t fake_clock(void) { return s_fake_ms += 10; }
static int test_deadline(void)
{
    int fails = 0;
    for (int with = 0; with < 2; ++with) {
        bool hit = false;
        ftx_rx_opts_t o; ftx_rx_default_opts(&o);
        o.clock_ms = fake_clock; o.budget_ms = 0; o.deadline_ms = with ? 100u : 0u;
        s_fake_ms = 0;
        g_opts = &o;
        run(true, &hit);
        g_opts = NULL;
        ftx_rx_stats_t st; ftx_rx_last_stats(&st);
        printf("deadline %s: %u clock checks in the last decode, deadline_hit %d\n", with ? "100 ms" : "none", (unsigned)(s_last_checks), (int)st.deadline_hit);
        if (with && (!st.deadline_hit || s_last_checks * 10u > 100u + 20u)) { printf("FAIL: the decode ran past the deadline\n"); fails++; }
        if (!with && st.deadline_hit) { printf("FAIL: deadline_hit without a deadline\n"); fails++; }
    }
    return fails;
}

int main(void)
{
    int fails = 0;
    bool hit_hold = false, hit_push = false;
    const int late_hold = run(true, &hit_hold), late_push = run(false, &hit_push);
    printf("hold: next slot captured %d ms late, signal at DT -0.3 s %s\n", late_hold, hit_hold ? "decoded" : "missed");
    printf("push during the decode: %d ms late, signal %s\n", late_push, hit_push ? "decoded" : "missed");
    if (late_hold != 0) { printf("FAIL: with the hold the capture should start on time\n"); fails++; }
    if (!hit_hold) { printf("FAIL: with the hold the signal should decode\n"); fails++; }
    if (late_push < 500) { printf("FAIL: the test should show the late start without the hold\n"); fails++; }
    fails += test_deadline();
    if (fails) return 1;
    printf("ftx_hold: all passed\n");
    return 0;
}
