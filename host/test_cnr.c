/* test_cnr.c — the Cooee NR networks (dsp/ap_cnr.c), voice and CW, each against the PyTorch
 * model it was exported from (cnr_golden.h, cnr_cw_golden.h, written by
 * tools/nr_train/export_c.py), and the sliced execution against whole hops. */
#include "ap_cnr.h"
#include "cnr_golden.h"
#include "cnr_cw_golden.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void check_net(cnr_net_t net, const float *gin, const float *gout, int n)
{
    static ap_cnr_t a, b;
    CHECK(ap_cnr_init(&a) == 0 && ap_cnr_init(&b) == 0, "init");
    ap_cnr_set_net(&a, net); ap_cnr_set_net(&b, net);
    enum { H = CNR_HOP, NMAX = CNR_GOLDEN_N > CNR_CW_GOLDEN_N ? CNR_GOLDEN_N : CNR_CW_GOLDEN_N };
    static float ya[NMAX + CNR_DELAY + H], yb[NMAX + CNR_DELAY + H];
    float in[H];
    int nh = (n + CNR_DELAY + H - 1) / H;
    for (int h = 0; h < nh; ++h) {
        for (int i = 0; i < H; ++i) in[i] = h * H + i < n ? gin[h * H + i] : 0.0f;
        ap_cnr_hop(&a, in, ya + h * H);                 /* whole hops */
        ap_cnr_begin(&b, in);                           /* slices, one at a time */
        int left = CNR_STEPS, guard = 0;
        while ((left = ap_cnr_work(&b, 1)) > 0 && ++guard < 100) {}
        memcpy(yb + h * H, b.out, sizeof b.out);
    }
    double e = 0, p = 0, d = 0;
    const int skip = 10 * H;                            /* level normaliser settling */
    for (int i = skip; i < n - CNR_DELAY; ++i) {
        double r = gout[i], c = ya[i + CNR_DELAY];
        e += (c - r) * (c - r); p += r * r;
        d += fabs((double)ya[i] - yb[i]);
    }
    double err_db = 10 * log10(e / (p + 1e-30) + 1e-30);
    printf("  %s (%s): C int8 vs PyTorch: error %.1f dB of the output; slices vs whole hops: difference %.3g\n",
           net == CNR_CW ? "CW" : "voice", ap_cnr_name(net), err_db, d);
    CHECK(err_db < -35.0, "C engine departs from the trained %s model (%.1f dB)", ap_cnr_name(net), err_db);
    CHECK(d == 0.0, "sliced execution differs from whole hops (%s)", ap_cnr_name(net));
}

int main(void)
{
    printf("Cooee NR networks (%d int8 + %d float parameters each)\n", CNR_PARAMS_Q8, CNR_PARAMS_F32);
    check_net(CNR_VOICE, k_cnr_gold_in, k_cnr_gold_out, CNR_GOLDEN_N);
    check_net(CNR_CW, k_cnr_cw_gold_in, k_cnr_cw_gold_out, CNR_CW_GOLDEN_N);
    /* switching back and forth gives the same as a fresh start (the reset on a change) */
    static ap_cnr_t c, f;
    ap_cnr_init(&c); ap_cnr_init(&f);
    float in[CNR_HOP], yc[CNR_HOP], yf[CNR_HOP];
    for (int i = 0; i < CNR_HOP; ++i) in[i] = k_cnr_cw_gold_in[i + 2000];
    for (int h = 0; h < 20; ++h) ap_cnr_hop(&c, in, yc);
    ap_cnr_set_net(&c, CNR_CW); ap_cnr_set_net(&f, CNR_CW);
    double d = 0;
    for (int h = 0; h < 20; ++h) { ap_cnr_hop(&c, in, yc); ap_cnr_hop(&f, in, yf); for (int i = 0; i < CNR_HOP; ++i) d += fabs((double)yc[i] - yf[i]); }
    CHECK(d == 0.0, "a switched network keeps state from the other (%.3g)", d);
    printf(fails ? "FAILED\n" : "ALL PASSED\n");
    return fails != 0;
}
