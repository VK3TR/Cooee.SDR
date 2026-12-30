/* test_sim_radio.c: the desktop simulator's radio model (sim/sim_radio.c) gives the UI the
 * same geometry as app/main.c retune() (the receiver itself: test_sim_rx.c). */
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

int main(void)
{
    settings_defaults(&S);
    spec_init(&SP);

    /* 1x: the LO 12 kHz below the dial at the centre, the marker right of it, the USB passband above it */
    S.freq_hz = 14200000; S.mode = DM_USB; S.zoom = 1; S.decoder = DEC_OFF;
    sim_view(&S, sim_default_lo(&S), &ST, &SP);
    const float hpc1 = 160000.0f / SPEC_COLS;
    CHECK(ST.centre_hz == 14188000 && fabsf(ST.hz_per_col - hpc1) < 0.01f, "1x: centre %u, %.2f Hz a column", ST.centre_hz, ST.hz_per_col);
    CHECK(SP.marker_x == SPEC_COLS / 2 + (int)lroundf(12000.0f / hpc1), "1x: marker at %d", SP.marker_x);
    CHECK(SP.band_x0 == SP.marker_x + (int)lroundf(S.bw_lo[DM_USB] / hpc1) && SP.band_x1 == SP.marker_x + (int)lroundf(S.bw_hi[DM_USB] / hpc1),
          "1x USB: passband %d..%d", SP.band_x0, SP.band_x1);
    /* LSB: below the marker */
    S.mode = DM_LSB; sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(SP.band_x1 <= SP.marker_x && SP.band_x0 < SP.band_x1, "LSB: passband %d..%d below the marker %d", SP.band_x0, SP.band_x1, SP.marker_x);
    /* 4x and 5 kHz: centred on the dial */
    S.mode = DM_USB; S.zoom = 4; sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(ST.centre_hz == 14200000 && SP.marker_x == SPEC_COLS / 2 && fabsf(ST.hz_per_col - 40000.0f / SPEC_COLS) < 0.01f, "4x: centred, 40 kHz");
    S.zoom = ZOOM_N5; sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(ST.centre_hz == 14200000 && fabsf(ST.hz_per_col - 5000.0f / SPEC_COLS) < 0.01f, "5 kHz view: %.2f Hz a column", ST.hz_per_col);
    /* wide: 480 kHz, no decoder runs there */
    S.zoom = ZOOM_WIDE; S.decoder = DEC_FT8; sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(fabsf(ST.hz_per_col - 4.0f * SPEC_WIDE_STEP_HZ / SPEC_COLS) < 0.01f && sim_dec_run(&S) == DEC_OFF && !ST.audio_scope, "wide: 480 kHz, no decoder");

    /* FT8: the audio scope, no marker, the passband in audio Hz; AUDIO / RF swaps it */
    S.zoom = 1; S.freq_hz = 14074000; sim_view(&S, sim_default_lo(&S), &ST, &SP);
    const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS;
    CHECK(ST.audio_scope && SP.marker_x == -1 && SP.band_x0 == (int)lroundf(S.bw_lo[DM_USB] / ahpc), "FT8: audio scope, passband from %d", SP.band_x0);
    S.scope_flip = 1; sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(!ST.audio_scope && SP.marker_x >= 0, "FT8, RF: the RF view");
    S.scope_flip = 0;

    /* the shading is the band the demodulator takes (issue #28, rx_band): WFM the whole +-80 kHz (it
     * shaded +-FILTER, which WFM ignores), NFM its channel as the DSP clamps it, SAM-U one sideband */
    S.decoder = DEC_OFF; S.freq_hz = 101900000; S.mode = DM_WFM; S.zoom = 1; S.bw_hi[DM_WFM] = 15000;
    sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(SP.band_x0 <= SP.marker_x - (int)lroundf(80000.0f / hpc1) + 1 && SP.band_x1 >= SP.marker_x + (int)lroundf(80000.0f / hpc1) - 1,
          "WFM: shaded %d..%d, the whole window around %d", SP.band_x0, SP.band_x1, SP.marker_x);
    S.freq_hz = 29600000; S.mode = DM_NFM; S.bw_lo[DM_NFM] = 300; S.bw_hi[DM_NFM] = 2000;
    sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(SP.band_x1 - SP.marker_x == (int)lroundf(2500.0f / hpc1), "NFM, FILTER to 2 kHz: shaded to +%d columns (the 2.5 kHz the DSP keeps)", SP.band_x1 - SP.marker_x);
    S.freq_hz = 9580000; S.mode = DM_SAM; S.sam_sb = 1; S.bw_lo[DM_SAM] = 0; S.bw_hi[DM_SAM] = 4500;
    sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(SP.band_x0 >= SP.marker_x && SP.band_x1 == SP.marker_x + (int)lroundf(4500.0f / hpc1), "SAM-U: one sideband, %d..%d", SP.band_x0, SP.band_x1);
    S.sam_sb = 0;

    /* the dial down to 10 kHz: the LO stays at 38 kHz or more (tuner_lo_hz; it wrapped below 12 kHz) */
    S.freq_hz = 10000; S.mode = DM_USB;
    CHECK(sim_default_lo(&S) >= SET_LO_MIN_HZ && sim_default_lo(&S) < 100000u, "a 10 kHz dial: LO %lu Hz", (unsigned long)sim_default_lo(&S));
    S.freq_hz = 17200;
    CHECK(sim_default_lo(&S) == 38000u, "a 17.2 kHz dial: LO %lu Hz", (unsigned long)sim_default_lo(&S));

    /* the monitor holding its rows: no decoder, the RF view (FT8's audio scope goes) */
    S.freq_hz = 14074000; S.mode = DM_USB; S.decoder = DEC_FT8;
    sim_radio_set_monitor(true); sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(sim_dec_run(&S) == DEC_OFF && !ST.audio_scope && SP.marker_x >= 0, "monitor on: no decoder, RF view");
    sim_radio_set_monitor(false); sim_view(&S, sim_default_lo(&S), &ST, &SP);
    CHECK(sim_dec_run(&S) == DEC_FT8 && ST.audio_scope, "monitor off: FT8 and its audio scope again");

    /* decoder preset: FT8 picked on 20 m moves to 14.074 USB (band plan) */
    S.freq_hz = 14250000; S.mode = DM_LSB; S.decoder = DEC_FT8; sim_decoder_preset(&S);
    CHECK(S.freq_hz == 14074000 && S.mode == DM_USB, "FT8 preset on 20 m: %u Hz, mode %d", S.freq_hz, S.mode);

    /* a recording: the LO stays at its centre, the marker moves with the dial */
    S.decoder = DEC_OFF; S.mode = DM_USB; S.zoom = 1; S.freq_hz = 14100000;
    sim_view(&S, 14074000, &ST, &SP);
    CHECK(ST.centre_hz == 14074000 && SP.marker_x == SPEC_COLS / 2 + (int)lroundf(26000.0f / hpc1), "recording: centre %u, marker %d", ST.centre_hz, SP.marker_x);

    /* the panorama settings follow the settings */
    S.fft_ave = 3; S.wtf_auto_off = 1; S.fft_scale = 60; S.zoom = 1; S.decoder = DEC_OFF;
    sim_spec_settings(&S, &SP);
    CHECK(fabsf(SP.avg_k - 0.25f) < 1e-6f && !SP.auto_on && SP.range_db == 60 && fabsf(SP.ref_db - (-130.0f + 60)) < 0.01f,
          "panorama settings: avg %.2f, auto %d, scale %.0f/%.0f", SP.avg_k, SP.auto_on, SP.range_db, SP.ref_db);

    if (!fails) printf("sim_radio: all passed\n");
    return fails ? 1 : 0;
}
