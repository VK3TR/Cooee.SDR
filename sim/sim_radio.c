/* sim_radio.c: the radio side of the desktop simulator (see sim_radio.h). */
#include "sim_radio.h"
#include "band_plan.h"
#include "spec_fft.h"
#include "rx_chain.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SPEC_BOTTOM_DBM (-130.0f)          /* app/main.c: the panorama scale's bottom */

int sim_dec_run(const settings_t *s) { return zoom_wide(s->zoom) ? DEC_OFF : s->decoder; }

bool sim_audio_scope(const settings_t *s)
{
    const int d = sim_dec_run(s);
    const bool dflt = d == DEC_FT8 || d == DEC_FT4 || d == DEC_WSPR;
    return dflt != (s->scope_flip != 0);
}

static uint32_t if_shift(const settings_t *s)
{
    return s->mode == DM_WFM || sim_dec_run(s) == DEC_MESH ? 0u : SIM_IF_SHIFT_HZ;
}

/* the receive passband relative to the dial, Hz (as retune()'s shading) */
static void passband(const settings_t *s, float *a, float *b)
{
    const int lo = s->bw_lo[s->mode], hi = s->bw_hi[s->mode];
    switch (s->mode) {
    case DM_LSB: *a = (float)-hi; *b = (float)-lo; break;
    case DM_USB: case DM_CW: *a = (float)lo; *b = (float)hi; break;
    default: *a = (float)-hi; *b = (float)hi; break;
    }
}

static float hz_per_col(const settings_t *s)
{
    if (zoom_wide(s->zoom)) return (float)(zoom_wide_segs(s->zoom) * SPEC_WIDE_STEP_HZ) / SPEC_COLS;
    if (zoom_narrow(s->zoom)) return (float)s->zoom * 1000.0f / SPEC_COLS;
    return (float)RX_FS_IN / s->zoom / SPEC_COLS;      /* dsp/spec_fft.c spec_fft_hz_per_col() */
}

void sim_view(const settings_t *s, ui_status_t *st, spec_t *sp)
{
    const uint32_t dial = s->freq_hz, real = dial - if_shift(s);   /* the tuner lands exactly here */
    const float hpc = hz_per_col(s);
    /* at 1x the whole I/Q band around the LO fills the screen; at 2x, 4x and the narrow views it is centred on the dial */
    const uint32_t centre = s->zoom == 2 || s->zoom == 4 || zoom_narrow(s->zoom) ? dial : real;
    float a, b; passband(s, &a, &b);
    sp->marker_x = SPEC_COLS / 2 + (int)lroundf((float)((int64_t)dial - (int64_t)centre) / hpc);
    sp->band_x0 = sp->marker_x < 0 ? -1 : sp->marker_x + (int)lroundf(a / hpc);
    sp->band_x1 = sp->marker_x < 0 ? -1 : sp->marker_x + (int)lroundf(b / hpc);
    st->centre_hz = centre; st->hz_per_col = hpc;
    st->audio_scope = sim_audio_scope(s);
    if (st->audio_scope) {                           /* audio: 0 Hz at column 0, the passband shaded, no marker */
        const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS;
        float f0 = fabsf(a), f1 = fabsf(b);
        if (f0 > f1) { float t = f0; f0 = f1; f1 = t; }
        if (a < 0 && b > 0) { f0 = (float)s->bw_lo[s->mode]; f1 = (float)s->bw_hi[s->mode]; }
        sp->marker_x = -1;
        sp->band_x0 = (int)lroundf(f0 / ahpc);
        sp->band_x1 = (int)lroundf(f1 / ahpc);
        if (sp->band_x1 >= SPEC_COLS) sp->band_x1 = SPEC_COLS - 1;
        st->centre_hz = (uint32_t)(SPEC_AUD_SPAN_HZ / 2); st->hz_per_col = ahpc;
    }
    sp->guide_x[0] = sp->guide_x[1] = -1;
}

void sim_spec_settings(const settings_t *s, spec_t *sp)
{
    sp->avg_k = 1.0f / (1.0f + s->fft_ave);
    sp->auto_on = !s->wtf_auto_off;
    sp->pal_id = s->fft_color;
    sp->wf_gain_db = (s->wtf_gain - 50) * 0.4f;
    spec_set_wf_gamma(sp, (float)s->wtf_gamma / 10.0f);
    if (s->wtf_auto_off || !sp->au_valid) {          /* spec_scale(): manual, or before the auto level has a floor */
        float bottom = SPEC_BOTTOM_DBM;
        if (zoom_narrow(s->zoom) && !sim_audio_scope(s)) bottom -= s->zoom == ZOOM_N5 ? 10.0f : 7.0f;
        sp->range_db = s->fft_scale; sp->ref_db = bottom + s->fft_scale;
    }
}

void sim_decoder_preset(settings_t *s)
{
    uint32_t hz; uint8_t mode = s->mode;
    band_plan_preset(s->decoder, s->freq_hz, &hz, &mode);
    s->freq_hz = hz; s->mode = mode;
}

/* ---- the synthetic band ---- */

typedef struct { double f0, f1; float mw; } sig_t;   /* a signal: its power (mW) spread evenly over f0..f1 */
#define MAX_SIGS 3000

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
static uint32_t hash2(uint32_t a, uint32_t b) { return hash32(a * 0x9e3779b9u ^ hash32(b + 0x632be5abu)); }
static float unit(uint32_t h) { return (float)(h >> 8) / 16777216.0f; }    /* 0..1 */
static float dbm_mw(float dbm) { return powf(10.0f, dbm / 10.0f); }

/* slow fading: up to +-depth dB, a period of 8-40 s that depends on the signal */
static float qsb(uint32_t h, uint32_t t_ms, float depth)
{
    const float per = 8.0f + 32.0f * unit(hash32(h ^ 0x51ed27u));
    return depth * sinf(6.2831853f * ((float)t_ms / 1000.0f / per + unit(h)));
}

typedef struct { double lo, hi; } seg_t;
static const seg_t BC_SW[] = {                       /* short-wave broadcast bands, Hz */
    { 3900e3, 4000e3 }, { 4750e3, 5060e3 }, { 5900e3, 6200e3 }, { 7200e3, 7450e3 }, { 9400e3, 9900e3 },
    { 11600e3, 12100e3 }, { 13570e3, 13870e3 }, { 15100e3, 15800e3 }, { 17480e3, 17900e3 },
    { 21450e3, 21850e3 }, { 25670e3, 26100e3 },
};
static const seg_t HAM[] = {                         /* HF amateur bands (region 3), Hz */
    { 1800e3, 1875e3 }, { 3500e3, 3800e3 }, { 7000e3, 7300e3 }, { 10100e3, 10150e3 }, { 14000e3, 14350e3 },
    { 18068e3, 18168e3 }, { 21000e3, 21450e3 }, { 24890e3, 24990e3 }, { 28000e3, 29700e3 },
};
static const double FT8_HZ[] = { 1840e3, 3573e3, 7074e3, 10136e3, 14074e3, 18100e3, 21074e3, 24915e3, 28074e3 };
static const double FT4_HZ[] = { 3575e3, 7047.5e3, 10140e3, 14080e3, 18104e3, 21140e3, 24919e3, 28180e3 };

typedef struct { sig_t *v; int n; double a, b; uint32_t t; } gen_t;
static void put(gen_t *g, double f0, double f1, float dbm)
{
    if (g->n >= MAX_SIGS || f1 < g->a || f0 > g->b) return;
    g->v[g->n++] = (sig_t){ f0, f1, dbm_mw(dbm) };
}
/* speech over f0..f1 (f0 nearest the carrier): pieces that fall off away from it and change every
 * 150 ms, so a sideband has the uneven, moving look of a voice rather than a flat block */
static void voice(gen_t *g, double f0, double f1, float dbm, uint32_t h)
{
    if (fmax(f0, f1) < g->a || fmin(f0, f1) > g->b) return;
    const int n = 8;
    const double w = (f1 - f0) / n;
    for (int k = 0; k < n; ++k) {
        const float r = unit(hash2(h + (uint32_t)k, g->t / 150u));
        const float lvl = dbm - 1.5f * (float)k - 12.0f * r * r;
        const double a = f0 + k * w, b = a + w;
        put(g, fmin(a, b), fmax(a, b), lvl);
    }
}
/* every grid point of [lo, hi) inside the range, with its hash */
/* (the grid starts at lo, so a signal stays where it is when the view moves) */
#define GRID(g, lo, hi, step, salt, h, f)                                                                  \
    for (int64_t k_ = (int64_t)fmax(0.0, floor(((g)->a - (lo)) / (step)) - 1.0);                          \
         (lo) + (double)k_ * (step) < (hi) && (lo) + (double)k_ * (step) <= (g)->b + (step); ++k_)         \
        for (double f = (lo) + (double)k_ * (step); f >= 0; f = -1)                                        \
            for (uint32_t h = hash2((uint32_t)(int64_t)llround(f / 10.0), (salt)), once_ = 1; once_; once_ = 0)

/* FT8/FT4 slots: tones in 200-2800 Hz above the dial frequency, sent in the slot's first 12.6 s (FT4 5 s) */
static void digi(gen_t *g, double dial, bool ft4)
{
    const uint32_t slot_ms = ft4 ? 7500u : 15000u, on_ms = ft4 ? 5000u : 12640u;
    const uint32_t slot = g->t / slot_ms, in = g->t % slot_ms;
    if (in < 500u || in > 500u + on_ms || dial + 3000 < g->a || dial > g->b) return;
    const double w = ft4 ? 90.0 : 50.0;
    const int n = 4 + (int)(hash2(slot, (uint32_t)dial) % 14u);
    for (int k = 0; k < n; ++k) {
        const uint32_t h = hash2(slot * 31u + (uint32_t)k, (uint32_t)dial);
        const double f = dial + 200.0 + 2600.0 * unit(h);
        put(g, f, f + w, -118.0f + 26.0f * unit(hash32(h)));
    }
}

static int gen_signals(double a, double b, uint32_t t_ms, sig_t *v)
{
    gen_t g = { v, 0, a, b, t_ms };
    /* FM broadcast: 200 kHz grid, 180 kHz wide */
    GRID(&g, 87.7e6, 108e6, 200e3, 1u, h, f)
        if (unit(h) < 0.45f) put(&g, f - 90e3, f + 90e3, -70.0f + 40.0f * unit(hash32(h)) + qsb(h, t_ms, 1.0f));
    /* medium-wave broadcast: 9 kHz grid; short wave: 5 kHz; a carrier and +-4.5 kHz of sidebands */
    GRID(&g, 531e3, 1611e3, 9e3, 2u, h, f)
        if (unit(h) < 0.5f) {
            const float c = -95.0f + 45.0f * unit(hash32(h)) + qsb(h, t_ms, 3.0f);
            put(&g, f - 1, f + 1, c); voice(&g, f + 50, f + 4500, c - 10.0f, h); voice(&g, f - 50, f - 4500, c - 10.0f, h);
        }
    for (unsigned i = 0; i < sizeof BC_SW / sizeof BC_SW[0]; ++i)
        GRID(&g, BC_SW[i].lo, BC_SW[i].hi, 5e3, 3u, h, f)
            if (unit(h) < 0.3f) {
                const float c = -105.0f + 50.0f * unit(hash32(h)) + qsb(h, t_ms, 6.0f);
                put(&g, f - 1, f + 1, c); voice(&g, f + 50, f + 4500, c - 10.0f, h); voice(&g, f - 50, f - 4500, c - 10.0f, h);
            }
    /* amateur bands: CW in the first 60 kHz, SSB above it (LSB below 10 MHz), the digital windows */
    for (unsigned i = 0; i < sizeof HAM / sizeof HAM[0]; ++i) {
        const double cw_end = HAM[i].lo + (HAM[i].hi - HAM[i].lo < 100e3 ? 30e3 : 60e3);
        GRID(&g, HAM[i].lo, cw_end, 500.0, 4u, h, f)
            if (unit(h) < 0.06f && (hash2(h, t_ms / 120u) & 3u) != 0)   /* keyed: on 3/4 of the time */
                put(&g, f - 25, f + 25, -122.0f + 38.0f * unit(hash32(h)) + qsb(h, t_ms, 6.0f));
        GRID(&g, cw_end + 10e3, HAM[i].hi, 3e3, 5u, h, f)
            if (unit(h) < 0.12f && (hash2(h, t_ms / 700u) % 5u) != 0) {    /* speech: pauses */
                const bool lsb = f < 10e6;
                const float lvl = -118.0f + 42.0f * unit(hash32(h)) + qsb(h, t_ms, 8.0f);
                if (lsb) voice(&g, f - 300, f - 2700, lvl, h); else voice(&g, f + 300, f + 2700, lvl, h);
            }
    }
    for (unsigned i = 0; i < sizeof FT8_HZ / sizeof FT8_HZ[0]; ++i) digi(&g, FT8_HZ[i], false);
    for (unsigned i = 0; i < sizeof FT4_HZ / sizeof FT4_HZ[0]; ++i) digi(&g, FT4_HZ[i], true);
    /* everywhere: sparse steady carriers (utility stations, birdies) */
    GRID(&g, 100e3, 2000e6, 1e3, 6u, h, f)
        if (unit(h) < 0.015f) put(&g, f - 10, f + 10, -118.0f + 28.0f * unit(hash32(h)));
    return g.n;
}

/* noise in mW per Hz: the HF atmospheric noise rises toward the low bands; flat above 30 MHz */
static double n0_mw(double f)
{
    double db = -155.0;
    if (f < 30e6) db += 15.0 * log10(30e6 / fmax(f, 100e3));
    return pow(10.0, db / 10.0);
}

static double power_in(const sig_t *v, int n, double f0, double f1)
{
    double p = 0;
    for (int i = 0; i < n; ++i) {
        const double lo = fmax(f0, v[i].f0), hi = fmin(f1, v[i].f1);
        if (hi > lo) p += v[i].mw * (hi - lo) / (v[i].f1 - v[i].f0);
    }
    return p;
}

static uint32_t s_rng = 0x2545f491u;
static float expo(void)                              /* exponential, mean 1: a noise bin's power */
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return -logf(((float)(s_rng >> 8) + 0.5f) / 16777216.0f);
}

static sig_t s_sig[MAX_SIGS];

void sim_columns(const settings_t *s, const ui_status_t *st, uint32_t t_ms, float *cols)
{
    if (st->audio_scope) {                           /* audio 0..3 kHz: the RF on the dial's side(s), filtered */
        const double dial = s->freq_hz, ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS;
        float a, b; passband(s, &a, &b);
        const int n = gen_signals(dial - 3100, dial + 3100, t_ms, s_sig);
        const bool lsb = s->mode == DM_LSB, both = s->mode != DM_USB && s->mode != DM_CW && !lsb;
        for (int i = 0; i < SPEC_COLS; ++i) {
            const double fa0 = i * ahpc, fa1 = fa0 + ahpc, fm = 0.5 * (fa0 + fa1);
            double p = 0;
            if (!lsb) p += power_in(s_sig, n, dial + fa0, dial + fa1) + n0_mw(dial) * ahpc * expo();
            if (lsb || both) p += power_in(s_sig, n, dial - fa1, dial - fa0) + n0_mw(dial) * ahpc * expo();
            const bool in = lsb ? (-fm >= a && -fm <= b) : both ? (fm <= b) : (fm >= a && fm <= b);
            cols[i] = 10.0f * (float)log10(p) + (in ? 0.0f : -30.0f);
        }
        return;
    }
    const double hpc = st->hz_per_col, c = st->centre_hz;
    const double a = c - (SPEC_COLS / 2 + 0.5) * hpc, b = c + (SPEC_COLS / 2 + 0.5) * hpc;
    const int n = gen_signals(a, b, t_ms, s_sig);
    for (int i = 0; i < SPEC_COLS; ++i) {
        const double f0 = c + (i - SPEC_COLS / 2 - 0.5) * hpc, f1 = f0 + hpc;
        const double p = power_in(s_sig, n, f0, f1) + n0_mw(0.5 * (f0 + f1)) * hpc * expo();
        cols[i] = 10.0f * (float)log10(p);
    }
}

float sim_smeter_dbm(const settings_t *s, uint32_t t_ms)
{
    float a, b; passband(s, &a, &b);
    const double f0 = (double)s->freq_hz + a, f1 = (double)s->freq_hz + b;
    const int n = gen_signals(f0, f1, t_ms, s_sig);
    return 10.0f * (float)log10(power_in(s_sig, n, f0, f1) + n0_mw(s->freq_hz) * (f1 - f0));
}

float sim_snr_db(const spec_t *sp, const float *cols)
{
    float tmp[SPEC_COLS];
    memcpy(tmp, cols, sizeof tmp);
    for (int i = 1; i < SPEC_COLS; ++i) {
        const float v = tmp[i]; int j = i - 1;
        while (j >= 0 && tmp[j] > v) { tmp[j + 1] = tmp[j]; --j; }
        tmp[j + 1] = v;
    }
    const float noise = tmp[SPEC_COLS / 2];
    float sig = -200.0f;
    int x0 = sp->band_x0, x1 = sp->band_x1;
    if (sp->marker_x < 0) return 0.0f;
    if (x0 > x1) { const int t = x0; x0 = x1; x1 = t; }
    if (x1 < 0 || x0 >= SPEC_COLS) return 0.0f;
    if (x0 < 0) x0 = 0;
    for (int x = x0; x <= x1 && x < SPEC_COLS; ++x) if (cols[x] > sig) sig = cols[x];
    return sig - noise < 0 ? 0.0f : sig - noise;
}
