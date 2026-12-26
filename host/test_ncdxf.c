/* test_ncdxf.c — the NCDXF beacon schedule and the dash detector on synthetic beacons:
 * the call sign in Morse at 22 wpm, then four 1 s dashes 10 dB apart, a 650 Hz tone in
 * noise band-limited like the CW filter (400-900 Hz). */
#include "ncdxf.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

#define FS 16000
#define SLOT (FS * 10)
static float buf[SLOT];

static uint32_t rng = 12345;
static float gauss(void)
{
    float u, v, s;
    do {
        rng = rng * 1664525u + 1013904223u; u = (rng >> 8) / 8388608.0f - 1.0f;
        rng = rng * 1664525u + 1013904223u; v = (rng >> 8) / 8388608.0f - 1.0f;
        s = u * u + v * v;
    } while (s >= 1 || s == 0);
    return u * sqrtf(-2 * logf(s) / s);
}

static const char *morse(char c)
{
    static const char *L[26] = { ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",
                                 "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.." };
    static const char *D[10] = { "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----." };
    if (c >= 'A' && c <= 'Z') return L[c - 'A'];
    if (c >= '0' && c <= '9') return D[c - '0'];
    return "";
}

/* One beacon slot: call at amplitude a, dashes at a, a/sqrt(10), ... ; noise of power 1
 * in the filter (band-pass 400-900 Hz: two biquads). snr_db: 100 W tone power over noise. */
static void make_slot(const char *call, float snr_db, int with_signal)
{
    const float a = sqrtf(2.0f * powf(10.0f, snr_db / 10.0f));       /* tone power a^2/2 */
    const int unit = (int)(FS * 1.2 / 22);
    int n = 0;
    float key[SLOT]; memset(key, 0, sizeof key);
    for (const char *p = call; *p; ++p) {
        for (const char *m = morse(*p); *m; ++m) {
            int len = *m == '-' ? 3 * unit : unit;
            for (int i = 0; i < len && n < SLOT; ++i) key[n++] = 1;
            n += unit;
        }
        n += 2 * unit;                                   /* letter gap: 3 units */
    }
    n = SLOT - 4 * FS - 4 * FS / 20;                     /* the dashes end the slot, 50 ms apart */
    for (int d = 0; d < 4; ++d) {
        float g = powf(10.0f, -d / 2.0f);                /* -10 dB each */
        for (int i = 0; i < FS && n < SLOT; ++i) key[n++] = g;
        n += FS / 20;
    }
    /* noise: white through a 400-900 Hz band-pass (RBJ, two sections), scaled to power 1 */
    static float nz[SLOT];
    double w0 = 2 * M_PI * 650 / FS, q = 1.3, al = sin(w0) / (2 * q);
    double b0 = al, b2 = -al, a0 = 1 + al, a1 = -2 * cos(w0), a2 = 1 - al;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0, u1 = 0, u2 = 0, z1 = 0, z2 = 0, e = 0;
    for (int i = 0; i < SLOT; ++i) {
        double x = gauss();
        double y = (b0 * x + b2 * x2 - a1 * y1 - a2 * y2) / a0; x2 = x1; x1 = x; y2 = y1; y1 = y;
        double z = (b0 * y + b2 * u2 - a1 * z1 - a2 * z2) / a0; u2 = u1; u1 = y; z2 = z1; z1 = z;
        nz[i] = (float)z; e += z * z;
    }
    float k = (float)sqrt(SLOT / e);
    for (int i = 0; i < SLOT; ++i)
        buf[i] = nz[i] * k + (with_signal ? a * key[i] * sinf(2 * (float)M_PI * 650 * i / FS) : 0);
}

static int got_band = -9, got_beacon = -9, got_dashes = -9; static float got_snr;
static void on_report(int band, int beacon, int dashes, float snr, void *ctx)
{
    (void)ctx; got_band = band; got_beacon = beacon; got_dashes = dashes; got_snr = snr;
}

static int detect(const char *call, float snr_db, float *snr_out)
{
    static ncdxf_rx_t r;
    ncdxf_rx_init(&r, FS, on_report, NULL);
    make_slot(call, snr_db, 1);
    got_dashes = -9;
    /* slot 5 of the cycle on band 0 (VK6RBP), then 1 s of the next slot to close it */
    int64_t t0 = 1798250000000LL - 1798250000000LL % 180000 + 50000;
    ncdxf_rx_push(&r, buf, SLOT, t0, 0);
    ncdxf_rx_push(&r, buf, FS, t0 + 10000, 0);
    if (snr_out) *snr_out = got_snr;
    return got_dashes;
}

int main(void)
{
    /* the schedule: hh:00:00 4U1UN on 14.100, YV5B on 18.110, OA4B 21.150, LU4AA 24.930, CS3B 28.200 */
    const int64_t H = 1798250000000LL - 1798250000000LL % 3600000;  /* an hour boundary */
    CHECK(ncdxf_on_air(0, H, NULL) == 0, "14.100 at hh:00:00 is 4U1UN");
    CHECK(ncdxf_on_air(1, H, NULL) == 17, "18.110 at hh:00:00 is YV5B");
    CHECK(ncdxf_on_air(2, H, NULL) == 16, "21.150 at hh:00:00 is OA4B");
    CHECK(ncdxf_on_air(3, H, NULL) == 15, "24.930 at hh:00:00 is LU4AA");
    CHECK(ncdxf_on_air(4, H, NULL) == 14, "28.200 at hh:00:00 is CS3B");
    int left;
    CHECK(ncdxf_on_air(0, H + 12000, &left) == 1 && left == 8000, "14.100 at hh:00:12 is VE8AT, 8 s left (%d)", left);
    CHECK(ncdxf_on_air(1, H + 12000, NULL) == 0, "4U1UN steps up to 18.110 at hh:00:10");
    CHECK(ncdxf_on_air(0, H + 3 * 60000 + 50000, NULL) == 5, "14.100 at hh:03:50 is VK6RBP");
    CHECK(ncdxf_on_air(4, H + 179000, NULL) == 13, "28.200 at hh:02:59 is OH2B");
    /* the band from the dial: CW with a 400-900 Hz filter, dial 650 Hz below */
    CHECK(ncdxf_band(14099350u, 400, 900) == 0, "14.09935 CW: 14.100 band");
    CHECK(ncdxf_band(28199350u, 400, 900) == 4, "28.19935 CW: 28.200 band");
    CHECK(ncdxf_band(14090000u, 400, 900) < 0, "14.090: no beacon in the passband");

    /* the detector */
    float snr;
    int d = detect("VK6RBP", 35, &snr);
    CHECK(got_band == 0 && got_beacon == 5, "report: band 0, VK6RBP (%d %d)", got_band, got_beacon);
    CHECK(d == 4, "35 dB: all four dashes (%d)", d);
    CHECK(snr > 31 && snr < 38, "35 dB: SNR %.1f", snr);
    /* (a dash at -5 dB in the filter is +1.2 dB of power, on the edge: the levels below
     * keep each last dash heard clearly above or below that) */
    d = detect("RR9O", 22, &snr);            /* the 9 and the O are long runs of dahs */
    CHECK(d == 3, "22 dB, RR9O: 100 W, 10 W, 1 W (%d)", d);
    CHECK(snr > 18 && snr < 25, "22 dB: SNR %.1f", snr);
    d = detect("JA2IGY", 15, &snr);
    CHECK(d == 2, "15 dB: 100 W and 10 W (%d, SNR %.1f)", d, snr);
    d = detect("4X6TU", 3, &snr);
    CHECK(d == 1, "3 dB: the 100 W dash only (%d, SNR %.1f)", d, snr);
    /* noise only: never a beacon */
    int false_hits = 0;
    for (int k = 0; k < 40; ++k) {
        static ncdxf_rx_t r;
        ncdxf_rx_init(&r, FS, on_report, NULL);
        make_slot("ZL6B", 0, 0);
        got_dashes = -9;
        ncdxf_rx_push(&r, buf, SLOT, H, 0);
        ncdxf_rx_push(&r, buf, FS, H + 10000, 0);
        false_hits += got_dashes > 0;
        CHECK(got_dashes == 0, "noise only: reported not heard (%d)", got_dashes);
    }
    CHECK(false_hits == 0, "noise: %d false beacons in 40 slots", false_hits);
    /* retuned mid-slot (band -1 for part of it): nothing reported for that slot */
    {
        static ncdxf_rx_t r;
        ncdxf_rx_init(&r, FS, on_report, NULL);
        make_slot("ZL6B", 30, 1);
        got_dashes = -9;
        ncdxf_rx_push(&r, buf, SLOT / 2, H, -1);
        ncdxf_rx_push(&r, buf + SLOT / 2, SLOT / 2, H + 5000, 0);
        ncdxf_rx_push(&r, buf, FS, H + 10000, 0);
        CHECK(got_dashes == -9, "half a slot: no report (%d)", got_dashes);
    }
    printf(fails ? "ncdxf: FAILED\n" : "ncdxf: OK\n");
    return fails != 0;
}
