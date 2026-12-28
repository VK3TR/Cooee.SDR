/* test_m17_voice.c — M17 voice (decoders/m17_voice.c): Codec 2 payload to 16 kHz audio.
 *
 * A speech-like test signal (a glottal pulse train with moving pitch through two moving formant
 * resonators, in syllables) is encoded by Codec 2 (third_party/codec2, the same sources as the
 * firmware) into M17 payloads, then played through m17_voice as the radio does: one 40 ms frame
 * arrives, the decoder task decodes it, the audio interrupt reads 2 ms blocks. Checks:
 *   the 8 -> 16 kHz interpolator: passband gain and image rejection;
 *   3200 (voice) and 1600 (voice + data): Codec 2 gets the payload bytes in order, and the
 *   output is, sample for sample, what it returned, interpolated, after the 120 ms prebuffer
 *   (codec2_decode is wrapped, -Wl,--wrap: Codec 2's unvoiced phases come from one random
 *   generator shared by every decoder, so a second decoder cannot be the reference); the
 *   decoded speech follows the input's envelope; then the audio is handed back to the
 *   receiver (read returns false) once the tail has played;
 *   from begin until the first voice, and for a data-only stream: silence (the 4FSK is muted);
 *   a frame with a high FEC error rate plays as silence;
 *   frames that arrive late: an underrun, then the prebuffer again, no lost voice;
 *   the decoder far behind: frames dropped and counted, never a crash.
 */
#include "m17_voice.h"
#include "codec2.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define NFR     50                       /* 2 s of 40 ms frames */
#define BLK     32                       /* 2 ms at 16 kHz: the audio interrupt's block */
static int16_t g_speech[NFR * 320];      /* 8 kHz */

/* ------------------------------------------------------------------ the test speech */
static void make_speech(void)
{
    double y1[2] = { 0 }, y2[2] = { 0 }, ph = 0;
    for (int i = 0; i < NFR * 320; ++i) {
        double t = i / 8000.0;
        double f0 = 110 + 30 * sin(2 * M_PI * 0.7 * t);               /* pitch */
        double env = fmax(0, sin(2 * M_PI * 2.5 * t));                /* syllables */
        ph += f0 / 8000.0;
        double x = 0;
        if (ph >= 1) { ph -= 1; x = 1; }                              /* glottal pulse */
        double F[2] = { 600 + 200 * sin(2 * M_PI * 1.1 * t), 1400 + 500 * sin(2 * M_PI * 0.9 * t) };
        double *Y[2] = { y1, y2 }, out = 0;
        for (int k = 0; k < 2; ++k) {                                 /* two resonators, 80 Hz wide */
            double r = exp(-M_PI * 80 / 8000.0), c = 2 * r * cos(2 * M_PI * F[k] / 8000.0);
            double y = x + c * Y[k][0] - r * r * Y[k][1];
            Y[k][1] = Y[k][0]; Y[k][0] = y; out += y;
        }
        g_speech[i] = (int16_t)lrint(fmax(-32000, fmin(32000, 1500 * env * out)));
    }
}

/* M17 payloads: data type 2 (voice): 2 x 3200; type 3 (voice + data): 1600 + 8 data bytes */
static void encode(int dt, uint8_t pl[NFR][16])
{
    struct CODEC2 *c = codec2_create(dt == 2 ? CODEC2_MODE_3200 : CODEC2_MODE_1600);
    for (int f = 0; f < NFR; ++f) {
        if (dt == 2) {
            codec2_encode(c, pl[f], g_speech + 320 * f);
            codec2_encode(c, pl[f] + 8, g_speech + 320 * f + 160);
        } else {
            codec2_encode(c, pl[f], g_speech + 320 * f);
            for (int i = 8; i < 16; ++i) pl[f][i] = (uint8_t)(0xA0 + i);
        }
    }
    codec2_destroy(c);
}

/* codec2_decode, wrapped: every call's bytes and speech, in order */
#define MAXC (4 * NFR)
static uint8_t g_cbits[MAXC][8];
static int16_t g_csp[NFR * 320 * 2];
static int g_nc, g_nsp;
void __real_codec2_decode(struct CODEC2 *c, short speech[], const unsigned char *bits);
void __wrap_codec2_decode(struct CODEC2 *c, short speech[], const unsigned char *bits);
void __wrap_codec2_decode(struct CODEC2 *c, short speech[], const unsigned char *bits)
{
    __real_codec2_decode(c, speech, bits);
    int n = codec2_samples_per_frame(c);
    if (g_nc < MAXC) memcpy(g_cbits[g_nc++], bits, 8);
    if (g_nsp + n <= (int)(sizeof g_csp / sizeof g_csp[0])) { memcpy(g_csp + g_nsp, speech, (size_t)n * 2); g_nsp += n; }
}
static void record_reset(void) { g_nc = g_nsp = 0; }

/* the expected 16 kHz output: what Codec 2 returned, through a fresh interpolator */
static void reference(int16_t *ref)
{
    float hist[M17V_UP_HIST] = { 0 };
    m17_voice_upsample(hist, g_csp, g_nsp, ref);
}

/* the decoded speech's 20 ms energy envelope against the input's: correlation, at the codec's
 * delay (the best of 0 to 3 frames; Codec 2 delays its output by its analysis window) */
static double envelope_corr_at(const int16_t *a, const int16_t *b, int n);
static double envelope_corr(const int16_t *a, const int16_t *b, int n)
{
    double best = -1;
    for (int lag = 0; lag < 4; ++lag) { double c = envelope_corr_at(a, b + 160 * lag, n - 160 * lag); if (c > best) best = c; }
    return best;
}
static double envelope_corr_at(const int16_t *a, const int16_t *b, int n)
{
    double ea[NFR * 2], eb[NFR * 2], ma = 0, mb = 0, sab = 0, saa = 0, sbb = 0;
    int nf = n / 160;
    for (int f = 0; f < nf; ++f) {
        ea[f] = eb[f] = 0;
        for (int i = 0; i < 160; ++i) { ea[f] += (double)a[160 * f + i] * a[160 * f + i]; eb[f] += (double)b[160 * f + i] * b[160 * f + i]; }
        ea[f] = log10(ea[f] + 1); eb[f] = log10(eb[f] + 1); ma += ea[f]; mb += eb[f];
    }
    ma /= nf; mb /= nf;
    for (int f = 0; f < nf; ++f) { sab += (ea[f] - ma) * (eb[f] - mb); saa += (ea[f] - ma) * (ea[f] - ma); sbb += (eb[f] - mb) * (eb[f] - mb); }
    return sab / sqrt(saa * sbb + 1e-12);
}

/* ------------------------------------------------------------------ the radio's three contexts */
static float g_out[(NFR + 20) * 640];
static int g_nout, g_false_blocks;

/* one 40 ms frame period: 20 audio blocks; returns how many came back "not replaced" */
static int period(m17_voice_t *v)
{
    int nf = 0;
    for (int b = 0; b < 20; ++b) {
        float blk[BLK];
        for (int i = 0; i < BLK; ++i) blk[i] = 0.5f;          /* the receiver's audio (4FSK buzz) */
        bool rep = m17_voice_read(v, blk, BLK);
        if (!rep) { nf++; for (int i = 0; i < BLK; ++i) CHECK(blk[i] == 0.5f, "not replaced: untouched"); }
        memcpy(g_out + g_nout, blk, sizeof blk); g_nout += BLK;
    }
    return nf;
}

static void play(m17_voice_t *v, int dt, uint8_t pl[NFR][16], const float *ber)
{
    g_nout = 0; g_false_blocks = 0;
    g_false_blocks += period(v);                              /* before the transmission */
    m17_voice_begin(v);
    g_false_blocks += period(v);                              /* the LSF frame: no voice yet */
    for (int f = 0; f < NFR; ++f) {
        m17_voice_frame(v, pl[f], (uint8_t)dt, ber ? ber[f] : 0.01f);
        m17_voice_work(v);
        g_false_blocks += period(v);
    }
    m17_voice_end(v);
    for (int k = 0; k < 8; ++k) g_false_blocks += period(v);  /* the tail, then the receiver again */
}

/* ------------------------------------------------------------------ tests */
static void test_upsample(void)
{
    for (int fi = 0; fi < 2; ++fi) {
        double f = fi ? 3000 : 1000;
        int16_t in[800], out[1600]; float hist[M17V_UP_HIST] = { 0 };
        for (int i = 0; i < 800; ++i) in[i] = (int16_t)lrint(10000 * sin(2 * M_PI * f * i / 8000.0));
        m17_voice_upsample(hist, in, 800, out);
        double c = 0, s = 0, ci = 0, si = 0, fim = 16000 / 2 - f;    /* the image at 8 kHz - f */
        for (int i = 400; i < 1600; ++i) {
            c += out[i] * cos(2 * M_PI * f * i / 16000.0); s += out[i] * sin(2 * M_PI * f * i / 16000.0);
            ci += out[i] * cos(2 * M_PI * fim * i / 16000.0); si += out[i] * sin(2 * M_PI * fim * i / 16000.0);
        }
        double a = 2 * sqrt(c * c + s * s) / 1200, ai = 2 * sqrt(ci * ci + si * si) / 1200;
        double g = 20 * log10(a / 10000), im = 20 * log10(ai / 10000 + 1e-9);
        if (fi == 0) CHECK(fabs(g) < 0.1, "1 kHz: gain %.2f dB", g);
        else CHECK(fabs(g + 0.15) < 0.2, "3 kHz: gain %.2f dB (filter -0.15)", g);
        CHECK(im < (fi ? -30 : -60), "%.0f Hz image %.1f dB", fim, im);
    }
}

static void test_stream(int dt)
{
    static uint8_t pl[NFR][16];
    static int16_t ref[NFR * 640];
    encode(dt, pl);
    m17_voice_t *v = m17_voice_create();
    CHECK(v, "create");
    if (!v) return;
    record_reset();
    play(v, dt, pl, NULL);
    reference(ref);
    int nb = 0;
    for (int f = 0; f < NFR; ++f)
        for (int h = 0; h < (dt == 2 ? 2 : 1); ++h) nb += memcmp(g_cbits[(dt == 2 ? 2 : 1) * f + h], pl[f] + 8 * h, 8) != 0;
    CHECK(g_nc == (dt == 2 ? 2 : 1) * NFR && nb == 0, "Codec 2 got %d frames, %d with other bytes", g_nc, nb);
    double ec = envelope_corr(g_speech, g_csp, NFR * 320);
    CHECK(ec > 0.9, "data type %d: decoded envelope correlation %.3f", dt, ec);
    /* 40 ms before (not replaced), 40 ms of LSF (silence), then the prebuffer: frames 1 and 2
     * buffer (silence), frame 3's period plays from the start */
    const int lead = 640, start = 640 + 640 + 2 * 640;
    CHECK(g_false_blocks == 20 + 20 * 8 - 40, "blocks left to the receiver: %d (20 before; after the end, all but the 80 ms tail)", g_false_blocks);
    int bad = 0, nz = 0;
    for (int i = lead; i < start; ++i) nz += g_out[i] != 0;
    CHECK(nz == 0, "silence from begin until the prebuffer is full: %d non-zero", nz);
    for (int i = 0; i < NFR * 640; ++i) if (g_out[start + i] != ref[i] / 32768.0f) bad++;
    CHECK(bad == 0, "data type %d: %d of %d samples differ from what Codec 2 returned", dt, bad, NFR * 640);
    double e_in = 0, e_out = 0;
    for (int i = 0; i < NFR * 320; ++i) e_in += (double)g_speech[i] * g_speech[i];
    for (int i = 0; i < NFR * 640; ++i) e_out += (double)ref[i] * ref[i] / 2;    /* 2 samples per input */
    double r = 10 * log10(e_out / e_in);
    CHECK(fabs(r) < 6, "data type %d: decoded speech level %+.1f dB of the input", dt, r);
    m17_voice_stats_t st; m17_voice_get_stats(v, &st);
    CHECK(st.frames == NFR && st.codec_frames == (uint32_t)(dt == 2 ? 2 * NFR : NFR) && st.underruns == 0 && st.frames_dropped == 0 && st.pcm_dropped == 0,
          "stats: frames %u codec %u underruns %u dropped %u/%u", st.frames, st.codec_frames, st.underruns, st.frames_dropped, st.pcm_dropped);
    printf("m17_voice: data type %d (%s): bit-exact, level %+.1f dB, envelope correlation %.3f, %zu B + 2 Codec 2 states of heap\n",
           dt, dt == 2 ? "3200" : "1600", r, ec, m17_voice_mem_bytes());
    m17_voice_destroy(v);
}

static void test_data_only_and_mute(void)
{
    static uint8_t pl[NFR][16];
    encode(2, pl);
    m17_voice_t *v = m17_voice_create();
    /* a data-only stream: begin, frames of type 1 are not voice: muted until the end */
    m17_voice_begin(v);
    g_nout = 0;
    for (int f = 0; f < 5; ++f) { m17_voice_frame(v, pl[f], 1, 0); m17_voice_work(v); CHECK(period(v) == 0, "data only: replaced"); }
    int nz = 0; for (int i = 0; i < g_nout; ++i) nz += g_out[i] != 0;
    CHECK(nz == 0, "data only: silence, %d non-zero", nz);
    m17_voice_end(v);
    CHECK(period(v) == 20, "data only: the receiver's audio again after the end");
    /* high-ber frames: silence in their place */
    float ber[NFR]; for (int f = 0; f < NFR; ++f) ber[f] = f >= 20 && f < 25 ? 0.2f : 0.01f;
    play(v, 2, pl, ber);
    m17_voice_stats_t st; m17_voice_get_stats(v, &st);
    CHECK(st.frames_muted == 5, "muted frames %u", st.frames_muted);
    const int start = 640 + 640 + 2 * 640;
    nz = 0; for (int i = start + 20 * 640; i < start + 25 * 640; ++i) nz += g_out[i] != 0;
    CHECK(nz == 0, "the high-ber frames play as silence: %d non-zero", nz);
    nz = 0; for (int i = start + 25 * 640 + 640; i < start + 30 * 640; ++i) nz += g_out[i] != 0;
    CHECK(nz > 1000, "voice again after them: %d non-zero", nz);
    m17_voice_destroy(v);
}

static void test_late_frames(void)
{
    static uint8_t pl[NFR][16];
    static int16_t ref[NFR * 640];
    encode(2, pl);
    m17_voice_t *v = m17_voice_create();
    record_reset();
    g_nout = 0;
    m17_voice_begin(v);
    for (int f = 0; f < NFR; ++f) {
        m17_voice_frame(v, pl[f], 2, 0.01f);
        m17_voice_work(v);
        period(v);
        if (f == 10) for (int k = 0; k < 5; ++k) period(v);     /* 200 ms with no frame: a fade */
    }
    m17_voice_end(v);
    for (int k = 0; k < 8; ++k) period(v);
    reference(ref);
    m17_voice_stats_t st; m17_voice_get_stats(v, &st);
    CHECK(st.underruns == 1, "one underrun: %u", st.underruns);
    /* every decoded sample still played, in order: the output without its silences is the reference */
    int j = 0, bad = 0;
    for (int i = 0; i < g_nout && j < NFR * 640; ++i) {
        if (g_out[i] == 0 && ref[j] != 0) continue;
        if (g_out[i] != ref[j] / 32768.0f) bad++;
        j++;
    }
    CHECK(j == NFR * 640 && bad < 50, "after an underrun: %d of %d samples played, %d differ", j, NFR * 640, bad);
    /* the decoder far behind: the frame ring fills, the rest is dropped and counted */
    m17_voice_begin(v);
    for (int f = 0; f < 40; ++f) m17_voice_frame(v, pl[f], 2, 0.01f);
    m17_voice_get_stats(v, &st);
    CHECK(st.frames_dropped == 40 - M17V_FRAMES_N, "dropped %u", st.frames_dropped);
    CHECK(m17_voice_work(v) == M17V_FRAMES_N, "the decoder catches up with what it kept");
    m17_voice_end(v);
    m17_voice_destroy(v);
}

int main(void)
{
    make_speech();
    test_upsample();
    test_stream(2);
    test_stream(3);
    test_data_only_and_mute();
    test_late_frames();
    if (g_fail) { printf("m17_voice: %d FAILED\n", g_fail); return 1; }
    printf("m17_voice: all passed\n");
    return 0;
}
