/* test_sim_radio.c: the desktop simulator's radio model (sim/sim_radio.c) gives the UI the
 * same geometry as app/main.c retune(), and its synthetic band stays put when the view moves. */
#include "sim_radio.h"
#include "ili9488.h"
#include "spec_fft.h"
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
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static settings_t S; static ui_status_t ST; static spec_t SP;

/* the column that holds hz in the current RF view */
static int col_of(double hz) { return SPEC_COLS / 2 + (int)lround((hz - ST.centre_hz) / ST.hz_per_col); }

int main(void)
{
    settings_defaults(&S);
    spec_init(&SP);

    /* 1x: the LO 12 kHz below the dial at the centre, the marker right of it, the USB passband above it */
    S.freq_hz = 14200000; S.mode = DM_USB; S.zoom = 1; S.decoder = DEC_OFF;
    sim_view(&S, &ST, &SP);
    const float hpc1 = 160000.0f / SPEC_COLS;
    CHECK(ST.centre_hz == 14188000 && fabsf(ST.hz_per_col - hpc1) < 0.01f, "1x: centre %u, %.2f Hz a column", ST.centre_hz, ST.hz_per_col);
    CHECK(SP.marker_x == SPEC_COLS / 2 + (int)lroundf(12000.0f / hpc1), "1x: marker at %d", SP.marker_x);
    CHECK(SP.band_x0 == SP.marker_x + (int)lroundf(S.bw_lo[DM_USB] / hpc1) && SP.band_x1 == SP.marker_x + (int)lroundf(S.bw_hi[DM_USB] / hpc1),
          "1x USB: passband %d..%d", SP.band_x0, SP.band_x1);
    /* LSB: below the marker */
    S.mode = DM_LSB; sim_view(&S, &ST, &SP);
    CHECK(SP.band_x1 <= SP.marker_x && SP.band_x0 < SP.band_x1, "LSB: passband %d..%d below the marker %d", SP.band_x0, SP.band_x1, SP.marker_x);
    /* 4x and 5 kHz: centred on the dial */
    S.mode = DM_USB; S.zoom = 4; sim_view(&S, &ST, &SP);
    CHECK(ST.centre_hz == 14200000 && SP.marker_x == SPEC_COLS / 2 && fabsf(ST.hz_per_col - 40000.0f / SPEC_COLS) < 0.01f, "4x: centred, 40 kHz");
    S.zoom = ZOOM_N5; sim_view(&S, &ST, &SP);
    CHECK(ST.centre_hz == 14200000 && fabsf(ST.hz_per_col - 5000.0f / SPEC_COLS) < 0.01f, "5 kHz view: %.2f Hz a column", ST.hz_per_col);
    /* wide: 480 kHz, no decoder runs there */
    S.zoom = ZOOM_WIDE; S.decoder = DEC_FT8; sim_view(&S, &ST, &SP);
    CHECK(fabsf(ST.hz_per_col - 4.0f * SPEC_WIDE_STEP_HZ / SPEC_COLS) < 0.01f && sim_dec_run(&S) == DEC_OFF && !ST.audio_scope, "wide: 480 kHz, no decoder");

    /* FT8: the audio scope, no marker, the passband in audio Hz; AUDIO / RF swaps it */
    S.zoom = 1; S.freq_hz = 14074000; sim_view(&S, &ST, &SP);
    const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS;
    CHECK(ST.audio_scope && SP.marker_x == -1 && SP.band_x0 == (int)lroundf(S.bw_lo[DM_USB] / ahpc), "FT8: audio scope, passband from %d", SP.band_x0);
    S.scope_flip = 1; sim_view(&S, &ST, &SP);
    CHECK(!ST.audio_scope && SP.marker_x >= 0, "FT8, RF: the RF view");
    S.scope_flip = 0;

    /* decoder preset: FT8 picked on 20 m moves to 14.074 USB (band plan) */
    S.freq_hz = 14250000; S.mode = DM_LSB; S.decoder = DEC_FT8; sim_decoder_preset(&S);
    CHECK(S.freq_hz == 14074000 && S.mode == DM_USB, "FT8 preset on 20 m: %u Hz, mode %d", S.freq_hz, S.mode);

    /* the band stays put: a broadcast carrier keeps its frequency when the view moves.
     * Find the strongest column on 31 m, then look 20 kHz higher with the dial moved. */
    S.decoder = DEC_OFF; S.mode = DM_AM; S.zoom = 4; S.freq_hz = 9600000;
    sim_view(&S, &ST, &SP);
    float a[SPEC_COLS], b[SPEC_COLS];
    sim_columns(&S, &ST, 1000, a);
    int best = 0; for (int i = 1; i < SPEC_COLS; ++i) if (a[i] > a[best]) best = i;
    const double hz = ST.centre_hz + (best - SPEC_COLS / 2) * (double)ST.hz_per_col;
    S.freq_hz = 9605000; sim_view(&S, &ST, &SP);
    sim_columns(&S, &ST, 1000, b);
    const int nb = col_of(hz);
    int best2 = 0; for (int i = 1; i < SPEC_COLS; ++i) if (b[i] > b[best2]) best2 = i;
    CHECK(a[best] > -100.0f, "31 m: a station on screen (%.1f dBm)", a[best]);
    CHECK(nb >= 0 && nb < SPEC_COLS && abs(best2 - nb) <= 1, "31 m: the strongest carrier moved with the view (column %d, expected %d)", best2, nb);

    /* the S-meter: on that carrier well above the noise beside it */
    S.freq_hz = (uint32_t)lround(hz); const float on = sim_smeter_dbm(&S, 1000);
    S.freq_hz = 8250000; S.mode = DM_USB; const float off = sim_smeter_dbm(&S, 1000);   /* outside the broadcast bands */
    CHECK(on > off + 10.0f, "S-meter: on the carrier %.1f dBm, off it %.1f dBm", on, off);

    /* SNR: the strongest passband column over the median; 0 with the audio scope */
    S.mode = DM_AM; S.freq_hz = (uint32_t)lround(hz); sim_view(&S, &ST, &SP); sim_columns(&S, &ST, 1000, a);
    CHECK(sim_snr_db(&SP, a) > 10.0f, "SNR on the carrier: %.1f dB", sim_snr_db(&SP, a));
    S.decoder = DEC_FT8; S.freq_hz = 14074000; S.mode = DM_USB; sim_view(&S, &ST, &SP); sim_columns(&S, &ST, 3000, a);
    CHECK(sim_snr_db(&SP, a) == 0.0f, "SNR with the audio scope: 0");

    /* FT8 slots: tones in the passband during the first 12.6 s of a slot, none at 14 s */
    sim_columns(&S, &ST, 15000u * 1000u + 5000u, a);
    float top = -300; for (int i = 0; i < SPEC_COLS; ++i) if (a[i] > top) top = a[i];
    sim_columns(&S, &ST, 15000u * 1000u + 14000u, b);
    float top2 = -300; for (int i = 0; i < SPEC_COLS; ++i) if (b[i] > top2) top2 = b[i];
    CHECK(top > top2 + 10.0f, "FT8: tones at 5 s of a slot (%.1f dBm), none at 14 s (%.1f dBm)", top, top2);

    /* the panorama settings follow the settings */
    S.fft_ave = 3; S.wtf_auto_off = 1; S.fft_scale = 60; S.zoom = 1; S.decoder = DEC_OFF;
    sim_spec_settings(&S, &SP);
    CHECK(fabsf(SP.avg_k - 0.25f) < 1e-6f && !SP.auto_on && SP.range_db == 60 && fabsf(SP.ref_db - (-130.0f + 60)) < 0.01f,
          "panorama settings: avg %.2f, auto %d, scale %.0f/%.0f", SP.avg_k, SP.auto_on, SP.range_db, SP.ref_db);

    if (!fails) printf("sim_radio: all passed\n");
    return fails ? 1 : 0;
}
