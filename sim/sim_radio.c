/* sim_radio.c: the radio side of the desktop simulator (see sim_radio.h). */
#include "sim_radio.h"
#include "band_plan.h"
#include "spec_fft.h"
#include "rx_chain.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SPEC_BOTTOM_DBM (-130.0f)          /* app/main.c: the panorama scale's bottom */

static bool s_monitor;                     /* DECODE > MONITOR holds its rows (sim_mon.c) */
void sim_radio_set_monitor(bool on) { s_monitor = on; }
bool sim_radio_monitor(void) { return s_monitor; }

/* as app/main.c dec_run(): no decoder in the wide views or while the monitor is on */
int sim_dec_run(const settings_t *s) { return zoom_wide(s->zoom) || s_monitor ? DEC_OFF : s->decoder; }

/* as app/main.c rx_mode_for() */
rx_mode_t sim_rx_mode(const settings_t *s)
{
    switch (s->mode) {
    case DM_LSB: return RX_MODE_LSB;
    case DM_USB: return RX_MODE_USB;
    case DM_CW:  return RX_MODE_CW;
    case DM_NFM: return RX_MODE_NFM;
    case DM_WFM: return RX_MODE_WFM;
    case DM_SAM: return s->sam_sb == 1 ? RX_MODE_SAMU : s->sam_sb == 2 ? RX_MODE_SAML : RX_MODE_SAM;
    default:     return RX_MODE_AM;
    }
}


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

/* the band the demodulator takes, as retune()'s shading (issue #28): RF a..b Hz from the dial,
 * audio af0..af1 Hz, with the DSP's own clamps (rx_band) */
static void passband(const settings_t *s, float *a, float *b, float *af0, float *af1)
{
    const rx_mode_t rm = sim_rx_mode(s);
    int lo = s->bw_lo[s->mode];
    if ((rm == RX_MODE_SAMU || rm == RX_MODE_SAML) && lo < 100) lo = 100;   /* as set_demod */
    rx_band(rm, (float)lo, (float)s->bw_hi[s->mode], a, b, af0, af1);
}

static float hz_per_col(const settings_t *s)
{
    if (zoom_wide(s->zoom)) return (float)(zoom_wide_segs(s->zoom) * SPEC_WIDE_STEP_HZ) / SPEC_COLS;
    if (zoom_narrow(s->zoom)) return (float)s->zoom * 1000.0f / SPEC_COLS;
    return (float)RX_FS_IN / s->zoom / SPEC_COLS;      /* dsp/spec_fft.c spec_fft_hz_per_col() */
}

uint32_t sim_default_lo(const settings_t *s) { return tuner_lo_hz(s->freq_hz, if_shift(s)); }   /* not below 38 kHz */

void sim_view(const settings_t *s, uint32_t real, ui_status_t *st, spec_t *sp)
{
    const uint32_t dial = s->freq_hz;
    const float hpc = hz_per_col(s);
    /* at 1x the whole I/Q band around the LO fills the screen; at 2x, 4x and the narrow views it is centred on the dial */
    const uint32_t centre = s->zoom == 2 || s->zoom == 4 || zoom_narrow(s->zoom) ? dial : real;
    float a, b, af0, af1; passband(s, &a, &b, &af0, &af1);
    sp->marker_x = SPEC_COLS / 2 + (int)lroundf((float)((int64_t)dial - (int64_t)centre) / hpc);
    sp->band_x0 = sp->marker_x < 0 ? -1 : sp->marker_x + (int)lroundf(a / hpc);
    sp->band_x1 = sp->marker_x < 0 ? -1 : sp->marker_x + (int)lroundf(b / hpc);
    st->centre_hz = centre; st->hz_per_col = hpc;
    st->audio_scope = sim_audio_scope(s);
    if (st->audio_scope) {                           /* audio: 0 Hz at column 0, the passband shaded, no marker */
        const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS, f0 = af0, f1 = af1;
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
