/* test_sim_rx.c: the desktop simulator's receiver (sim/sim_rx.c) on its synthetic band
 * (sim/sim_band.c) and on a recording (sim/sim_iqfile.c). The firmware's own DSP must turn
 * the simulated I/Q into what a listener expects: the S-meter and the panorama at a
 * carrier's level, a CW note keyed with the Morse, an AM station's music notes, a voice in
 * the SSB passband, the WFM stereo pilot, and a recording's tone after resampling. */
#include "sim_rx.h"
#include "sim_band.h"
#include "sim_radio.h"
#include "sim_iqfile.h"
#include "spec_fft.h"
#include "ili9488.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the panel is not drawn here (spectrum.c links the drawing code) */
void lcd_bus_reset_pin(bool h) { (void)h; }
void lcd_bus_delay_ms(uint32_t ms) { (void)ms; }
void lcd_bus_cmd(uint8_t c, const uint8_t *d, size_t n) { (void)c; (void)d; (void)n; }
void lcd_bus_pixels_begin(void) {}
void lcd_bus_pixels(const uint8_t *rgb, size_t n) { (void)rgb; (void)n; }
void lcd_bus_pixels_end(void) {}

static int fails;
static int verbose;                                          /* -v: also the checks that pass */
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } \
                           else if (verbose) { printf("ok: " __VA_ARGS__); printf("\n"); } } while (0)

static settings_t S, P; static ui_status_t ST; static spec_t SP;
static double s_t = 36000.0;                                 /* the radio's clock: 10:00:00 UTC */
#define AMAX (16000 * 12)
static float s_aud[AMAX]; static int s_na;

static void apply(void) { sim_view(&S, sim_rx_lo(&S), &ST, &SP); sim_rx_apply(&S, &P); P = S; }
/* run the receiver for sec seconds, keeping the audio of the last part, the status every 250 ms */
static void run(double sec)
{
    static float l[SIM_RX_AUDIO_MAX], r[SIM_RX_AUDIO_MAX];
    s_na = 0;
    double next_status = s_t + 0.25;
    for (double end = s_t + sec; s_t < end; s_t += SIM_RX_FRAMES / 160000.0) {
        const size_t n = sim_rx_block(&S, s_t, l, r);
        for (size_t i = 0; i < n && s_na < AMAX; ++i) s_aud[s_na++] = l[i];
        if (s_t >= next_status) { sim_rx_status(&S, &ST); next_status += 0.25; }
    }
}
/* power at f Hz in audio samples [i0, i1) (Goertzel), dB */
static float tone_db(int i0, int i1, float f)
{
    const float w = 2.0f * 3.14159265f * f / 16000.0f, c = 2.0f * cosf(w);
    float s1 = 0, s2 = 0;
    for (int i = i0; i < i1; ++i) { const float s0 = s_aud[i] + c * s1 - s2; s2 = s1; s1 = s0; }
    const float p = s1 * s1 + s2 * s2 - c * s1 * s2;
    return 10.0f * log10f(p / (float)((i1 - i0) * (i1 - i0)) + 1e-20f);
}
/* the strongest audio frequency between f0 and f1 (5 Hz steps) */
static float peak_hz(int i0, int i1, float f0, float f1)
{
    float best = f0, bp = -400;
    for (float f = f0; f <= f1; f += 5.0f) { const float p = tone_db(i0, i1, f); if (p > bp) { bp = p; best = f; } }
    return best;
}
static float band_db(int i0, int i1, float f0, float f1)
{
    double sum = 0;
    for (float f = f0; f <= f1; f += 25.0f) sum += pow(10.0, tone_db(i0, i1, f) / 10.0);
    return 10.0f * (float)log10(sum + 1e-30);
}
/* in how many quarter-seconds of the audio's last two thirds is the strongest frequency one of the
 * music notes (pentatonic 196-784 Hz, their octaves, the low voice an octave down)? */
static void note_hits(int *hits, int *tries)
{
    static const float NOTES[] = { 196.0f, 220.0f, 246.9f, 293.7f, 329.6f, 392.0f, 440.0f, 493.9f, 587.3f, 659.3f, 784.0f };
    *hits = *tries = 0;
    for (int i = s_na / 3; i + 4000 <= s_na; i += 4000, ++*tries) {
        const float f = peak_hz(i, i + 4000, 90.0f, 1600.0f);
        for (unsigned k = 0; k < 11; ++k)
            if (fabsf(f - NOTES[k]) < 6.0f || fabsf(f - 2 * NOTES[k]) < 10.0f || fabsf(f - 0.5f * NOTES[k]) < 4.0f) { ++*hits; break; }
    }
}
static const sim_sig_t *find(double a, double b, sim_sig_kind_t kind, float min_dbm, float max_dbm)
{
    static sim_sig_t v[600];
    const int n = sim_band_find(a, b, v, 600);
    for (int i = 0; i < n; ++i) if (v[i].kind == kind && v[i].dbm >= min_dbm && v[i].dbm <= max_dbm) return &v[i];
    return NULL;
}
static void tune(double hz, int mode) { S.freq_hz = (uint32_t)llround(hz); S.mode = (uint8_t)mode; apply(); }

int main(int argc, char **argv)
{
    verbose = argc > 1 && !strcmp(argv[1], "-v");
    settings_defaults(&S);
    S.rf_gain = 30; S.agc_mode = AGC_MEDIUM; S.nr_on = 0; S.decoder = DEC_OFF; S.zoom = 1; S.att_db = 0; S.preamp = 0; S.lna_gr = 0;
    spec_init(&SP);
    sim_rx_init();
    P = S; sim_rx_apply(&S, NULL); apply();

    /* a steady carrier outside the broadcast bands: the S-meter reads its level, the panorama
     * shows it in its column at that level, USB 1 kHz below it gives a 1 kHz note */
    const sim_sig_t *c = find(8.0e6, 9.0e6, SIM_SIG_CARRIER, -100.0f, -90.0f);
    CHECK(c != NULL, "a carrier of -100..-90 dBm on 8-9 MHz");
    if (c) {
        tune(c->hz - 1000.0, DM_USB);
        run(1.5);
        CHECK(fabsf(ST.smeter_dbm - c->dbm) < 3.0f, "S-meter %.1f dBm for a %.1f dBm carrier", ST.smeter_dbm, c->dbm);
        const float f = peak_hz(s_na / 2, s_na, 300.0f, 2500.0f);
        CHECK(fabsf(f - 1000.0f) <= 10.0f, "USB 1 kHz below the carrier: a %.0f Hz note", f);
        float cols[SPEC_COLS];
        sim_rx_columns(&S, &SP, &ST, s_t, cols, NULL);
        const int x = SPEC_COLS / 2 + (int)lround((c->hz - ST.centre_hz) / ST.hz_per_col);
        float pk = -300; int px = 0;
        for (int i = x - 3; i <= x + 3; ++i) if (i >= 0 && i < SPEC_COLS && cols[i] > pk) { pk = cols[i]; px = i; }
        CHECK(abs(px - x) <= 1 && fabsf(pk - c->dbm) < 3.0f, "panorama: the carrier at column %d (expected %d), %.1f dBm", px, x, pk);
        CHECK(sim_snr_db(&SP, cols) > 15.0f, "SNR %.1f dB on the carrier", sim_snr_db(&SP, cols));
    }

    /* CW: a note at the CW pitch while the key is down, nothing while it is up */
    const sim_sig_t *cw = find(7.0e6, 7.06e6, SIM_SIG_CW, -100.0f, -80.0f);
    CHECK(cw != NULL, "a CW signal of -100..-80 dBm on 40 m");
    if (cw) {
        S.agc_mode = AGC_OFF;                                /* levels as they are */
        tune(cw->hz - 700.0, DM_CW);
        const double t0 = s_t;
        run(6.0);
        double on_db = 0, off_db = 0; int non = 0, noff = 0;
        for (int i = 0; i + 160 <= s_na; i += 160) {         /* 10 ms pieces, away from the key's edges */
            const double t = t0 + (i + 80) / 16000.0 - 0.012; /* the chain's delay */
            const bool k1 = sim_band_cw_key(cw->hz, t - 0.01), k2 = sim_band_cw_key(cw->hz, t + 0.01);
            if (k1 != k2) continue;
            const float p = tone_db(i, i + 160, 700.0f);
            if (k1) { on_db += p; non++; } else { off_db += p; noff++; }
        }
        CHECK(non > 20 && noff > 20 && on_db / non > off_db / noff + 15.0, "CW: 700 Hz note %.1f dB above the key-up level (%d/%d pieces)",
              non && noff ? on_db / non - off_db / noff : 0.0, non, noff);
        S.agc_mode = AGC_MEDIUM;
    }

    /* AM music: the strongest audio is one of the notes (pentatonic 196-784 Hz, their octaves and the low voice) */
    const sim_sig_t *am = find(531e3, 1611e3, SIM_SIG_AM_MUSIC, -80.0f, -70.0f);
    CHECK(am != NULL, "an AM music station of -80..-70 dBm on medium wave");
    if (am) {
        tune(am->hz, DM_AM);
        run(3.0);
        int hits, tries; note_hits(&hits, &tries);
        CHECK(tries >= 3 && hits >= tries - 1, "AM: the strongest audio is a note in %d of %d quarter-seconds", hits, tries);
    }

    /* SSB voice: the audio sits in the passband (300-2700 Hz), little above 3.5 kHz */
    const sim_sig_t *v = find(14.1e6, 14.35e6, SIM_SIG_USB, -90.0f, -76.0f);
    CHECK(v != NULL, "a USB voice of -90..-76 dBm on 20 m");
    if (v) {
        tune(v->hz, DM_USB);
        run(10.0);
        float best = -400, ratio = 0;
        for (int i = 0; i + 8000 <= s_na; i += 8000) {       /* the loudest half-second (it may pause) */
            const float in = band_db(i, i + 8000, 300.0f, 2700.0f), out = band_db(i, i + 8000, 3500.0f, 7500.0f);
            if (in > best) { best = in; ratio = in - out; }
        }
        CHECK(ratio > 20.0f, "USB voice: %.1f dB more in 300-2700 Hz than in 3.5-7.5 kHz", ratio);
    }

    /* WFM: the stereo pilot locks */
    const sim_sig_t *w = find(88e6, 108e6, SIM_SIG_WFM, -70.0f, -40.0f);
    CHECK(w != NULL, "a WFM station");
    if (w) {
        tune(w->hz, DM_WFM);
        run(3.0);
        CHECK(ST.stereo, "WFM: the 19 kHz pilot locks (stereo)");
        int hits, tries; note_hits(&hits, &tries);
        CHECK(tries >= 3 && hits >= tries - 1, "WFM: the strongest audio is a note in %d of %d quarter-seconds (station %.1f dBm)", hits, tries, w->dbm);
    }

    /* NFM: a voice on a 2 m channel, in the audio band, the harmonics of its pitch on top */
    const sim_sig_t *nf = find(146e6, 148e6, SIM_SIG_NFM, -100.0f, -65.0f);
    CHECK(nf != NULL, "an NFM voice on 2 m");
    if (nf) {
        tune(nf->hz, DM_NFM);
        run(10.0);
        float best = -400, ratio = 0;
        for (int i = 0; i + 8000 <= s_na; i += 8000) {
            const float in = band_db(i, i + 8000, 300.0f, 2700.0f), out = band_db(i, i + 8000, 4000.0f, 7500.0f);
            if (in > best) { best = in; ratio = in - out; }
        }
        CHECK(ratio > 15.0f, "NFM voice: %.1f dB more in 300-2700 Hz than in 4-7.5 kHz", ratio);
    }

    /* a recording: 48 kHz float I/Q with a tone 10 kHz above its centre; USB 1 kHz below the
     * tone gives a 1 kHz note after the resampling to 160 kHz; the centre comes from the file name */
    {
        const char *path = "sim_rec_7074kHz_test.wav";
        FILE *f = fopen(path, "wb");
        const uint32_t fs = 48000, n = fs * 2, bytes = n * 8;
        uint8_t h[44] = "RIFF"; memcpy(h + 8, "WAVEfmt ", 8);
        const uint32_t riff = 36 + bytes, fmtlen = 16, byterate = fs * 8; const uint16_t fmt = 3, ch = 2, align = 8, bits = 32;
        memcpy(h + 4, &riff, 4); memcpy(h + 16, &fmtlen, 4); memcpy(h + 20, &fmt, 2); memcpy(h + 22, &ch, 2);
        memcpy(h + 24, &fs, 4); memcpy(h + 28, &byterate, 4); memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2);
        memcpy(h + 36, "data", 4); memcpy(h + 40, &bytes, 4);
        fwrite(h, 1, 44, f);
        for (uint32_t k = 0; k < n; ++k) {
            const float a = 2.0f * 3.14159265f * 10000.0f * (float)k / fs, iq[2] = { 0.1f * cosf(a), 0.1f * sinf(a) };
            fwrite(iq, 4, 2, f);
        }
        fclose(f);
        char err[200];
        sim_iqfile_t *r = sim_iqfile_open(path, err, sizeof err);
        CHECK(r && sim_iqfile_rate(r) == 48000, "recording opened (%s)", r ? "48 kHz" : err);
        CHECK(sim_iqfile_name_hz(path) == 7074000, "centre from the name: %u Hz", sim_iqfile_name_hz(path));
        CHECK(sim_iqfile_name_hz("x_14.074MHz_y.wav") == 14074000 && sim_iqfile_name_hz("SDRSharp_20261228_14074000Hz_IQ.wav") == 14074000,
              "centre from SDR# and MHz names");
        if (r) {
            sim_rx_use_file(r, 7074000, 1.0f);
            tune(7074000 + 10000 - 1000, DM_USB);
            run(1.5);
            const float fq = peak_hz(s_na / 2, s_na, 300.0f, 2500.0f);
            CHECK(fabsf(fq - 1000.0f) <= 10.0f, "recording: a %.0f Hz note", fq);
            CHECK(sim_rx_lo(&S) == 7074000, "recording: the LO stays at its centre");
            sim_rx_use_file(NULL, 0, 1.0f);
            sim_iqfile_close(r);
        }
        remove(path);
    }

    /* VLF: at a 17.2 kHz dial the columns below the 10 kHz floor are blank (app/main.c
     * spec_fft_blank_below), the others not; the x1 view gives the monitor its peak bins */
    {
        tune(17200.0, DM_USB); run(0.3);
        float cols[SPEC_COLS]; int8_t pos[SPEC_COLS];
        const bool have = sim_rx_columns(&S, &SP, &ST, s_t, cols, pos);
        int below = 0, blank_below = 0, blank_above = 0;
        for (int c = 0; c < SPEC_COLS; ++c) {
            const double f0 = ST.centre_hz + (c - SPEC_COLS / 2) * (double)ST.hz_per_col;   /* the column's lower edge */
            if (f0 < 10000.0) { below++; blank_below += cols[c] <= SPEC_NO_DATA_DB; }
            else blank_above += cols[c] <= SPEC_NO_DATA_DB;
        }
        CHECK(below > 50 && blank_below == below && blank_above == 0, "17.2 kHz dial: %d of %d columns below 10 kHz blank, %d above",
              blank_below, below, blank_above);
        CHECK(have, "x1: the peak bins for the monitor");
        S.zoom = 4; apply(); run(0.2);
        CHECK(sim_rx_columns(&S, &SP, &ST, s_t, cols, pos), "x4: the peak bins too");
        S.zoom = ZOOM_N5; apply(); run(0.5);
        CHECK(!sim_rx_columns(&S, &SP, &ST, s_t, cols, pos), "5 kHz view: none (the firmware gives them only for the I/Q band)");
        S.zoom = 1; apply();
    }

    if (!fails) printf("sim_rx: all passed\n");
    return fails ? 1 : 0;
}
