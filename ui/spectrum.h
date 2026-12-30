/* spectrum.h — 160 kHz panorama: averaged spectrum trace + scrolling waterfall.
 * Input: one row of SPEC_W column magnitudes in dB (from dsp/spec_fft, SPEC_COLS). The
 * panorama sits between the side rails of the screen (ui/ui.c), so it is 380 px wide. */
#ifndef SPECTRUM_H
#define SPECTRUM_H
#include <stdbool.h>
#include <stdint.h>
#include "gfx.h"

#define SPEC_W     380                /* = SPEC_COLS (dsp/spec_fft.h) */
#define WF_ROWS    208
#define SPEC_NLAB  16                 /* station names over the trace */
#define SPEC_LAB_LEN 14                /* the tallest waterfall: Panorama share 10 %, no decoder (202 rows) */

typedef struct {
    float   avg_db[SPEC_W];
    uint8_t wf[WF_ROWS][SPEC_W];      /* palette indices, ring */
    int     wf_head;
    uint32_t wf_seq;                  /* rows pushed so far (the screen mirror scrolls by the difference) */
    float   ref_db, range_db;         /* top of scale and span (stock "FFT scale"); the firmware feeds dBm */
    int     marker_x;                 /* tuned-frequency marker column, -1 none */
    float   avg_k;                    /* averaging factor (stock "FFT ave") */
    int     band_x0, band_x1;         /* receive passband shading (stock cyan band), -1 none */
    int     guide_x[2];               /* RTTY tuning guides on the audio scope: mark, space columns, -1 none */
    int     pal_id;                   /* waterfall palette (stock "FFT color") */
    float   wf_gain_db;               /* waterfall brightness offset (stock "WTF Gain") */
    uint8_t wf_lut[256];              /* waterfall level -> level after the gamma curve (spec_set_wf_gamma) */
    /* automatic scale: each row sets ref_db and range_db from the noise floor and
     * the strongest signals; au_c0..au_c1 are the columns the floor is taken from (c1 <= c0: all) */
    bool    auto_on, au_valid;
    bool    sharp;                    /* no 1-2-1 softening, a 1 px trace, harder auto colours (settings spec_sharp) */
    float   au_floor, au_head;        /* smoothed noise floor (dB) and the peaks above it (the 4th strongest column) */
    float   au_peak;                  /* the strongest column above the floor (dB): the trace's top */
    float   au_spread;                /* how far the noise reaches above the floor (dB) */
    uint8_t au_settle;                /* rows left that take the floor at once (spec_auto_settle) */
    uint8_t au_still;                 /* rows since the dial last moved (spec_auto_tuned) */
    bool    au_pend;                  /* the dial has left the span the scale was set on: settle once it rests */
    int     au_c0, au_c1;
    uint32_t au_hz, au_now_hz;        /* the dial when the scale last settled, and now (0: not yet told) */
    /* names over the trace (the schedule, ui/stations.c): text from column x, in label row
     * `row` (0 = the top, font_tiny's 14 px each), a tick under it at the station's column
     * col; bright when a signal is there */
    int     n_lab;
    struct { int16_t x, col; uint8_t row, bright; char t[SPEC_LAB_LEN + 1]; } lab[SPEC_NLAB];
} spec_t;

void spec_init(spec_t *s);
void spec_auto_settle(spec_t *s);     /* a band, zoom or gain change: follow the new floor at once for a few rows */
/* the dial moved (span_hz: the width shown): within the span the scale stays, as it does while the knob
 * turns; once the dial has left the span it was set on and rests for a few rows, spec_auto_settle() */
void spec_auto_tuned(spec_t *s, uint32_t hz, uint32_t span_hz);
void spec_push(spec_t *s, const float *col_db);
/* waterfall contrast: level = x^gamma (x 0..1; 1.0 linear, below brightens weak signals, above
 * darkens the noise). Rows already drawn keep their look. (Idea from GALENA SDR by Selenium2106.) */
void spec_set_wf_gamma(spec_t *s, float gamma);
void spec_draw(spec_t *s, int x, int y, int h_spec, int h_wf);
void spec_draw_at(spec_t *s, int x, int y, int h_spec, int y_wf, int h_wf);
#define SPEC_NPAL 5                   /* Inferno, Turbo, Rainbow, Magma, Okabe-Ito (MENU > Spectrum > Colours) */
#define SPEC_PAL_RED   5              /* waterfall palettes only a theme chooses (ui/theme.h) */
#define SPEC_PAL_AMBER 6
gfx_color_t spec_palette(uint8_t v);
/* the theme's scope colours (0xRRGGBB): ground, grid, the band, the trace, the tuning marker, the
 * labels (bright, dim); force_pal >= 0 replaces the user's waterfall palette (SPEC_PAL_*) */
void spec_set_theme(uint32_t bg, uint32_t grid, uint32_t band, uint32_t trace, uint32_t marker,
                    uint32_t lab, uint32_t lab_dim, int force_pal);
#define SPEC_GUIDE_MARK  RGB(250, 150, 40)   /* RTTY guide colours (the scale's M and S use them too) */
#define SPEC_GUIDE_SPACE RGB(90, 170, 255)
#endif
