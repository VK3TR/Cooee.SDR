/* test_dec_scratch.c — FT8/FT4 and WSPR share their largest DTCM buffers (decoders/dec_scratch.h).
 * On the radio the two sets lie at one address, so each decoder finds the other's data in them. Here
 * the sets are separate, so the test does the overwriting itself: between decodes it fills both
 * areas with a pattern, as the other decoder would leave them, then calls dec_scratch_clear() as
 * start_decoder does. Every decode must still find its message. It fails if the clear is left out,
 * or if a buffer's cache flag or key lies outside the area (the cache would be trusted with junk). */
#include "dec_scratch.h"
#include "ftx_rx.h"
#include "wspr_rx.h"
#include "wspr_msg.h"

#include <ft8/message.h>
#include <ft8/encode.h>
#include <ft8/constants.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS 16000
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint64_t s_rng = 12345;
static double urand(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return ((s_rng >> 11) + 0.5) * (1.0 / 9007199254740992.0);
}
static double gauss(void) { return sqrt(-2.0 * log(urand())) * cos(2 * M_PI * urand()); }

/* the other decoder's leftovers: a pattern over both areas */
static void scribble(uint8_t v)
{
    for (int k = DEC_SCRATCH_FTX; k <= DEC_SCRATCH_WSPR; ++k) memset(dec_scratch_base(k), v, dec_scratch_size(k));
}

/* ---- FT8: one 15 s slot, "CQ K1ABC FN42" at 1200 Hz, -17 dB in 2500 Hz: weak enough that the
 * LDPC belief propagation has bit errors to correct (a strong signal decodes without it, and would
 * not notice its edge tables). Noise sigma 0.02 at 16 kHz: 2500 Hz holds 0.3125 of its power. */
#define FT8_AMP (0.02 * sqrt(2.0 * 0.3125 * pow(10.0, -17.0 / 10.0)))
static bool dummy_lookup(ftx_callsign_hash_type_t t, uint32_t h, char *c) { (void)t; (void)h; c[0] = 0; return false; }
static void dummy_save(const char *c, uint32_t h) { (void)c; (void)h; }
static ftx_callsign_hash_interface_t hif = { dummy_lookup, dummy_save };
static char s_ft8_got[64];
static void on_ft8(const ftx_decode_t *d, void *u) { (void)u; if (!s_ft8_got[0]) snprintf(s_ft8_got, sizeof s_ft8_got, "%s", d->text); }
static int64_t s_ft8_slot = 1000LL * 15000;
static bool ft8_slot(void)
{
    static float a[17 * FS];
    const long n = sizeof a / sizeof a[0];
    for (long k = 0; k < n; ++k) a[k] = (float)(0.02 * gauss());
    ftx_message_t msg;
    if (ftx_message_encode(&msg, &hif, "CQ K1ABC FN42") != FTX_MESSAGE_RC_OK) { printf("encode failed\n"); exit(1); }
    uint8_t tones[FT8_NN];
    ft8_encode(msg.payload, tones);
    const long start = (long)((1.0 + 0.5) * FS), sps = (long)(FT8_SYMBOL_PERIOD * FS);
    double ph = 0;
    for (int s = 0; s < FT8_NN; ++s)
        for (long j = 0; j < sps; ++j) { ph += 2 * M_PI * (1200.0 + tones[s] * 6.25) / FS; a[start + s * sps + j] += (float)(FT8_AMP * sin(ph)); }
    if (!ftx_rx_start(FTX_RX_FT8, FS, 200.0f, 3000.0f)) { printf("ftx_rx_start failed\n"); exit(1); }
    const int64_t first_ms = s_ft8_slot - 1000;
    s_ft8_got[0] = 0;
    for (long rd = 0; rd < n; rd += 64) {
        ftx_rx_push(a + rd, 64, first_ms + rd * 1000 / FS);
        if (ftx_rx_decode_pending()) { ftx_rx_decode(on_ft8, NULL, -30.0f); break; }
    }
    ftx_rx_stop();
    s_ft8_slot += 15000 * 8;
    return !strcmp(s_ft8_got, "CQ K1ABC FN42");
}

/* ---- WSPR: one 2-minute slot, "K1ABC FN42 37" at 1500 Hz, -20 dB in 2500 Hz */
#define WSLOT_N ((120 + 1) * FS)
static char s_wspr_got[64];
static void on_wspr(const wspr_decode_t *d, void *u) { (void)u; if (!s_wspr_got[0]) snprintf(s_wspr_got, sizeof s_wspr_got, "%s", d->text); }
static int64_t s_wspr_slot = 1767225600000LL;          /* an even minute */
static bool wspr_slot(void)
{
    static float a[WSLOT_N];
    for (int i = 0; i < WSLOT_N; ++i) a[i] = (float)gauss();
    uint8_t sym[WSPR_NSYM];
    if (!wspr_encode("K1ABC FN42 37", sym)) { printf("wspr encode failed\n"); exit(1); }
    const double ts = 8192.0 / 12000.0, tdf = 12000.0 / 8192.0, amp = sqrt(2.0 * 2500.0 / (FS / 2.0) * pow(10.0, -20.0 / 10.0));
    const double t0 = 1.0 + 1.0;
    double ph = 0;
    for (int i = (int)(t0 * FS); i < WSLOT_N; ++i) {
        const int k = (int)((i / (double)FS - t0) / ts);
        if (k >= WSPR_NSYM) break;
        ph += 2 * M_PI * (1500.0 + (sym[k] - 1.5) * tdf) / FS;
        a[i] += (float)(amp * cos(ph));
    }
    if (!wspr_rx_start(FS, 1500.0f)) { printf("wspr_rx_start failed\n"); exit(1); }
    s_wspr_got[0] = 0;
    for (int i = 0; i < WSLOT_N; i += 160) wspr_rx_push(&a[i], 160, s_wspr_slot - 1000 + (int64_t)i * 1000 / FS);
    if (wspr_rx_decode_pending()) wspr_rx_decode(on_wspr, NULL, -99.0f);
    wspr_rx_stop();
    s_wspr_slot += 120000 * 3;
    return !strcmp(s_wspr_got, "K1ABC FN42 37");
}

int main(void)
{
    const size_t nf = dec_scratch_size(DEC_SCRATCH_FTX), nw = dec_scratch_size(DEC_SCRATCH_WSPR);
    printf("shared areas: FT8 %zu B, WSPR %zu B\n", nf, nw);
    CHECK(nf > 20000 && nw > 20000, "both areas hold their buffers (FT8 %zu, WSPR %zu B)", nf, nw);

    dec_scratch_clear();                                     /* as at the first decoder start */
    CHECK(ft8_slot(), "FT8 from power-on: \"%s\"", s_ft8_got);
    CHECK(ft8_slot(), "FT8, second slot: \"%s\"", s_ft8_got);
    scribble(0xA5); dec_scratch_clear();                     /* FT8 -> WSPR */
    CHECK(wspr_slot(), "WSPR after FT8: \"%s\"", s_wspr_got);
    scribble(0x5A); dec_scratch_clear();                     /* WSPR -> FT8 */
    CHECK(ft8_slot(), "FT8 after WSPR: \"%s\"", s_ft8_got);
    scribble(0xFF); dec_scratch_clear();                     /* FT8 -> WSPR again: its tables rebuilt */
    CHECK(wspr_slot(), "WSPR after FT8 again: \"%s\"", s_wspr_got);
    scribble(0x3C); dec_scratch_clear();
    CHECK(ft8_slot(), "FT8 after WSPR again: \"%s\"", s_ft8_got);

    printf(fails ? "dec_scratch: FAILED\n" : "dec_scratch: all passed\n");
    return fails != 0;
}
