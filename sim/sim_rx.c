/* sim_rx.c: the simulator's receiver (see sim_rx.h). The functions marked "as app/main.c"
 * copy the firmware's logic; keep them in step with it. */
#include "sim_rx.h"
#include "sim_band.h"
#include "sim_radio.h"
#include "rx_chain.h"
#include "audio_proc.h"
#include "ap_neural.h"
#include "noise_blanker.h"
#include "rf_agc.h"
#include "sonde_iq.h"
#include "spec_fft.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SMETER_CAL_DB   32.0f            /* app/main.c */
#define SPEC_BOTTOM_DBM (-130.0f)
#define SPEC_AUD_FLOOR_DB 10.0f
#define RF_GAIN_AGC     60               /* app/main.c: rf_gain >= this = RF AGC */
#define DRING           32768u           /* 16 kHz audio for the audio scope (2 s; a power of two) */
#define SIQ_N           8192u            /* the 32 kHz tap's ring */

static rx_t s_rx;
static nb_t s_nb;
static audio_proc_t s_ap;
static ap_hn_t *s_hn;
static rf_agc_t s_rfagc;
static sonde_iq_t s_siq;
static sonde_iq_sample_t s_siq_ring[SIQ_N];
static int16_t s_iq[2 * SIM_RX_FRAMES];
static int16_t s_snap[2 * SPEC_FFT_N];  /* the newest I/Q block, for the panorama */
static float s_dring[DRING]; static uint32_t s_dw;
static float s_level_dbfs = -120.0f;
static float s_pk;                      /* I/Q peak since the last status (RF AGC) */
static uint32_t s_clips;
static uint32_t s_now_ms;                /* the status calls' clock, 250 ms steps */
static sim_iqfile_t *s_file; static uint32_t s_file_hz; static float s_file_gain = 1.0f;
static sim_kiwi_t *s_kiwi; static uint32_t s_kiwi_hz;
static sim_rsp_t *s_rsp;

/* ---- as app/main.c ---- */
static bool rf_agc_on(const settings_t *s) { return s->rf_gain >= RF_GAIN_AGC; }
static int s_backoff_db;                 /* overload protection: IF gain taken off after clipping */
static int eff_gain(const settings_t *s)
{
    if (rf_agc_on(s)) return s_rfagc.gain;
    const int g = (int)s->rf_gain - s_backoff_db; return g < 0 ? 0 : g;
}
static float lna_gr_db(uint32_t hz) { return hz < 250000000u ? 24.0f : hz < 1000000000u ? 7.0f : 4.5f; }
static bool lna_on(const settings_t *s, uint32_t hz) { return s->lna_gr == 1 || (s->lna_gr == 2 && hz >= 1800000u && hz < 4500000u); }
static float front_gain_at(const settings_t *s, uint32_t hz)
{
    return (float)eff_gain(s) - (lna_on(s, hz) ? lna_gr_db(hz) : 0.0f) - (s->mix_gr ? 19.0f : 0.0f)
           + (s->preamp ? 15.0f : 0.0f);
}
static float front_gain_db(const settings_t *s) { return front_gain_at(s, s->freq_hz); }
static void apply_audio(const settings_t *s)
{
    ap_config_t c;
    ap_config_default(&c);
    const bool neural = s->nr_on && s->nr_type == NR_TYPE_NEURAL;
    if (neural && !s_hn) {
        s_hn = malloc(sizeof *s_hn);
        if (s_hn && ap_hn_init(s_hn) == 0) audio_proc_attach_hn(&s_ap, s_hn); else { free(s_hn); s_hn = NULL; }
    } else if (!neural && s_hn) { audio_proc_attach_hn(&s_ap, NULL); free(s_hn); s_hn = NULL; }
    c.nr_on = s->nr_on; c.nr_thresh = s->nr_thresh; c.nr_neural = neural;
    c.anf_mode = (s->mode == DM_WFM || s->mode == DM_CW) ? 0 : s->anf_mode;
    c.bw_hz = (float)(s->bw_hi[s->mode] - (s->mode == DM_USB || s->mode == DM_LSB || s->mode == DM_CW ? s->bw_lo[s->mode] : 0));
    c.agc_mode = (ap_agc_mode_t)s->agc_mode;
    c.agc_lim_db = 20.0f * log10f(s->agc_lim / 100.0f);
    c.agc_gain_db = s->agc_gain;
    c.manual_gain_db = s->man_gain;
    c.voice_comp = s->mode == DM_NFM ? s->voice_comp : 0;      /* walkie-talkie voices: NFM only */
    c.eq = s->mode == DM_WFM ? (ap_eq_preset_t)s->eq_type : AP_EQ_OFF;
    c.sql_on = s->sql_on;
    const float thr_dbm = -127.0f + s->sql_thresh * 0.94f;
    c.sql_thresh_db = thr_dbm + front_gain_db(s) + SMETER_CAL_DB;
    c.sql_hyst_db = 3.0f;
    c.asq_on = s->asql_on;
    c.asq_kind = s->mode == DM_NFM ? AP_ASQ_FM_NOISE : AP_ASQ_SNR;
    audio_proc_config(&s_ap, &c);
    nb_set(&s_nb, s->nb_on, (float)s->nb_thresh, s->nb_config + 1);
}

/* ---- set-up ---- */
void sim_rx_init(void)
{
    spec_fft_init();
    rx_init(&s_rx);
    nb_init(&s_nb);
    audio_proc_init(&s_ap);
    rf_agc_init(&s_rfagc, 40);
    sonde_iq_init(&s_siq, s_siq_ring, SIQ_N);
    sonde_iq_enable(&s_siq, 1);
}
void sim_rx_use_file(sim_iqfile_t *f, uint32_t centre_hz, float gain) { s_file = f; s_file_hz = centre_hz; s_file_gain = gain; }
bool sim_rx_file(void) { return s_file != NULL; }
void sim_rx_use_kiwi(sim_kiwi_t *k, float gain) { s_kiwi = k; s_kiwi_hz = 0; s_file_gain = gain; }
void sim_rx_use_rsp(sim_rsp_t *r, float gain) { s_rsp = r; s_file_gain = gain; }
uint32_t sim_rx_lo(const settings_t *s)
{
    return s_kiwi ? s_kiwi_hz : s_file ? s_file_hz : sim_default_lo(s);
}

/* the Kiwi's stream is ~12 kHz wide: keep the passband inside it with 300 Hz to spare,
 * and retune (centre on the passband) only when it would not be */
static void kiwi_follow(const settings_t *s)
{
    const float half = sim_kiwi_half_bw(s_kiwi) > 0 ? sim_kiwi_half_bw(s_kiwi) : 5880.0f;
    const int m = s->mode;
    float lo = (float)s->bw_lo[m], hi = (float)s->bw_hi[m];
    if (m == DM_LSB) { const float t = lo; lo = -hi; hi = -t; }
    else if (m == DM_AM || m == DM_SAM || m == DM_NFM || m == DM_WFM) { lo = -hi; }
    const double a = (double)s->freq_hz + lo, b = (double)s->freq_hz + hi;
    if (s_kiwi_hz && a >= s_kiwi_hz - half + 300.0 && b <= s_kiwi_hz + half - 300.0) return;
    s_kiwi_hz = (uint32_t)llround(0.5 * (a + b));
    sim_kiwi_tune(s_kiwi, s_kiwi_hz);
}
/* the RSP2 where the radio's tuner would be, with the firmware's gains: the IF gain (RF GAIN, the
 * RF AGC, the overload back-off), and the LNA, mixer and attenuator reductions as one LNA state */
static void rsp_follow(const settings_t *s)
{
    sim_rsp_tune(s_rsp, sim_default_lo(s));
    const float reduce = (lna_on(s, s->freq_hz) ? lna_gr_db(s->freq_hz) : 0.0f) + (s->mix_gr ? 19.0f : 0.0f) + (float)s->att_db;
    sim_rsp_gain(s_rsp, eff_gain(s), reduce, s->freq_hz);
}
float sim_rx_dbfs_per_dbm(const settings_t *s) { return front_gain_db(s) + SMETER_CAL_DB - (float)s->att_db; }
float sim_rx_dbfs_per_dbm_at(const settings_t *s, uint32_t hz) { return front_gain_at(s, hz) + SMETER_CAL_DB - (float)s->att_db; }

static void (*s_voice)(float *audio, size_t n);   /* M17 voice (sim_dec_m17_voice), or NULL */
void sim_rx_set_voice(void (*fn)(float *audio, size_t n)) { s_voice = fn; }
static bool s_mute;                      /* a scan sweeps: the tuner is elsewhere (app/main.c s_wide_mute) */
void sim_rx_mute(bool on) { s_mute = on; }

/* one block at lo_hz for a scan step (or a wide-view segment): the synthetic band anywhere; a
 * recording or a Kiwi only within its own band, faint noise elsewhere */
bool sim_rx_scan_iq(const settings_t *s, uint32_t lo_hz, double t_s, int16_t *seg)
{
    if (s_rsp) return sim_rsp_hop(s_rsp, lo_hz, s_file_gain, seg, SPEC_FFT_N);   /* the tuner hops, as the radio's */
    if (s_file || s_kiwi) {
        const double home = sim_rx_lo(s);
        for (int i = 0; i < 2 * SPEC_FFT_N; ++i) seg[i] = (int16_t)((i * 7919) % 3 - 1);
        if (fabs((double)lo_hz - home) < 80000.0) memcpy(seg, s_snap, 2 * SPEC_FFT_N * sizeof *seg);
    } else sim_band_iq((double)lo_hz, t_s, sim_rx_dbfs_per_dbm_at(s, lo_hz), seg, SPEC_FFT_N, true);
    return true;
}

void sim_rx_apply(const settings_t *s, const settings_t *p)
{
#define CH(f) (!p || memcmp(&s->f, &p->f, sizeof s->f))
    if (CH(mode) || CH(bw_lo) || CH(bw_hi) || CH(sam_sb)) {
        int lo = s->bw_lo[s->mode]; const int hi = s->bw_hi[s->mode];
        const rx_mode_t rm = sim_rx_mode(s);
        if ((rm == RX_MODE_SAMU || rm == RX_MODE_SAML) && lo < 100) lo = 100;
        rx_set_mode(&s_rx, rm, (float)lo, (float)hi);
    }
    if (CH(rf_gain)) { s_backoff_db = 0; if (rf_agc_on(s)) rf_agc_init(&s_rfagc, p && p->rf_gain < RF_GAIN_AGC ? p->rf_gain : 40); }
    if (s_kiwi) kiwi_follow(s);
    if (s_rsp) rsp_follow(s);
    const uint32_t lo = sim_rx_lo(s);
    const float shift = (float)((int64_t)s->freq_hz - (int64_t)lo);
    rx_set_shift(&s_rx, shift);
    sonde_iq_set_shift(&s_siq, shift);
    nb_set_shift(&s_nb, shift);
    if (p && !s_file && !s_kiwi && !s_rsp) {                                  /* a jump: the band's signals start afresh */
        const uint32_t plo = sim_default_lo(p);
        if ((lo > plo ? lo - plo : plo - lo) > 80000u) { sim_band_reset(); rf_agc_retune(&s_rfagc); }
    }
    if (CH(notch_on) || CH(notch_hz)) rx_set_notch(&s_rx, s->notch_on, (float)s->notch_hz, 80.0f);
    if (CH(wfm_stereo)) rx_set_stereo(&s_rx, s->wfm_stereo);
    apply_audio(s);                                      /* cheap: every change */
    if (CH(zoom)) spec_fft_dc_relearn();
#undef CH
}

/* ---- running ---- */
static float s_dec[SIM_RX_AUDIO_MAX];
static size_t s_ndec;
const float *sim_rx_dec_audio(size_t *n) { *n = s_ndec; return s_dec; }
const int16_t *sim_rx_iq(void) { return s_iq; }

static void source_block(const settings_t *s, double t_s, int16_t *lr, size_t frames)
{
    if (s_rsp) {
        rsp_follow(s);                                   /* the gains as the RF AGC or the back-off left them */
        sim_rsp_read(s_rsp, s_file_gain, lr, frames);
        for (size_t i = 0; i < 2 * frames; ++i) s_clips += lr[i] >= 32000 || lr[i] <= -32000;   /* overload protection */
    }
    else if (s_kiwi) sim_kiwi_read(s_kiwi, s_file_gain, lr, frames);
    else if (s_file) sim_iqfile_read(s_file, s_file_gain, lr, frames);
    else s_clips += sim_band_iq((double)sim_rx_lo(s), t_s, sim_rx_dbfs_per_dbm(s), lr, frames, false);
}

size_t sim_rx_block(const settings_t *s, double t_s, float *left, float *right)
{
    source_block(s, t_s, s_iq, SIM_RX_FRAMES);
    int16_t pk = 0;
    for (uint32_t i = 0; i < 2 * SIM_RX_FRAMES; i += 4) { const int16_t v = s_iq[i] < 0 ? (int16_t)-s_iq[i] : s_iq[i]; if (v > pk) pk = v; }
    if (pk / 32768.0f > s_pk) s_pk = pk / 32768.0f;
    nb_process_iq16(&s_nb, s_iq, SIM_RX_FRAMES);
    const bool stereo = s_rx.m.mode == RX_MODE_WFM && s_rx.stereo_on;
    size_t n = rx_process_stereo(&s_rx, s_iq, SIM_RX_FRAMES, left, stereo ? right : NULL, SIM_RX_AUDIO_MAX);
    sonde_iq_process(&s_siq, s_iq, SIM_RX_FRAMES);
    /* the decoders' audio (mono, before the NR and AGC): the audio scope reads it */
    for (size_t i = 0; i < n; ++i) s_dring[(s_dw + i) % DRING] = s_dec[i] = stereo ? 0.5f * (left[i] + right[i]) : left[i];
    s_dw += (uint32_t)n; s_ndec = n;
    memcpy(s_snap, s_iq, sizeof s_snap);
    if (stereo) audio_proc_run_stereo(&s_ap, left, right, n, s_level_dbfs);
    else {
        audio_proc_run(&s_ap, left, n, s_level_dbfs);
        if (s_voice) s_voice(left, n);                   /* an M17 transmission: its voice, or silence */
        memcpy(right, left, n * sizeof *left);
    }
    /* the codec's headphone volume: 6 bits, 1 dB steps, 0x39 = 0 dB (NAU88C22) */
    const float g = (zoom_wide(s->zoom) && !sim_audio_scope(s)) || s_mute ? 0.0f : powf(10.0f, ((float)s->volume - 57.0f) / 20.0f);
    for (size_t i = 0; i < n; ++i) { left[i] *= g; right[i] *= g; }
    return n;
}

/* as app/main.c audio_to_scale(): the audio scope's floor sits SPEC_AUD_FLOOR_DB above the bottom */
static void audio_to_scale(spec_t *sp, float *cols)
{
    static float tmp[SPEC_COLS], floor_db;
    int c0 = 0, c1 = SPEC_COLS - 1;
    if (sp->band_x0 >= 0 && sp->band_x1 - sp->band_x0 >= 12 && sp->band_x1 - sp->band_x0 < SPEC_COLS * 3 / 4) {
        c0 = sp->band_x0; c1 = sp->band_x1 < SPEC_COLS ? sp->band_x1 : SPEC_COLS - 1;
    }
    sp->au_c0 = c0; sp->au_c1 = c1;
    const int cn = c1 - c0 + 1;
    memcpy(tmp, cols + c0, (size_t)cn * sizeof tmp[0]);
    const int q = cn * 3 / 10;
    for (int lo = 0, hi = cn - 1; lo < hi;) {
        const float piv = tmp[(lo + hi) / 2]; int i = lo, j = hi;
        while (i <= j) {
            while (tmp[i] < piv) ++i;
            while (tmp[j] > piv) --j;
            if (i <= j) { const float t = tmp[i]; tmp[i] = tmp[j]; tmp[j] = t; ++i; --j; }
        }
        if (q <= j) hi = j; else if (q >= i) lo = i; else break;
    }
    const float nf = tmp[q];
    if (floor_db == 0.0f || fabsf(nf - floor_db) > 30.0f) floor_db = nf;
    else floor_db += 0.1f * (nf - floor_db);
    const float g = SPEC_BOTTOM_DBM + SPEC_AUD_FLOOR_DB - floor_db;
    for (int i = 0; i < SPEC_COLS; ++i) cols[i] += g;
}

bool sim_rx_columns(const settings_t *s, spec_t *sp, const ui_status_t *st, double t_s, float *cols, int8_t *pos)
{
    bool have_pos = false;
    const float to_dbm = front_gain_db(s) + SMETER_CAL_DB;           /* spec_to_dbm() */
    sp->au_c0 = sp->au_c1 = 0;
    if (sim_audio_scope(s)) {
        spec_fft_audio_columns(s_dring, DRING, s_dw - SPEC_AUD_N, RX_FS_OUT, cols);
        audio_to_scale(sp, cols);
        return false;
    }
    if (zoom_wide(s->zoom)) {                                        /* one I/Q block at each segment's LO */
        static int16_t seg[2 * SPEC_FFT_N];
        const int n = zoom_wide_segs(s->zoom);
        const uint32_t home = sim_rx_lo(s);
        spec_fft_dc_reject(!s->dc_show);
        for (int i = 0; i < SPEC_COLS; ++i) cols[i] = SPEC_NO_DATA_DB;
        for (int k = 0; k < n; ++k) {
            /* as app/main.c wide_start(): a segment's LO not below 38 kHz, the FFT told the LO used */
            const uint32_t seg_lo = tuner_seg_lo_hz(home, spec_fft_wide_seg_hz(k, n));
            if (s_rsp) continue;                         /* below: one segment a frame */
            if (s_file || s_kiwi) sim_rx_scan_iq(s, seg_lo, t_s, seg);
            else sim_band_iq((double)seg_lo, t_s, sim_rx_dbfs_per_dbm(s), seg, SPEC_FFT_N, true);
            spec_fft_columns_wide(seg, SPEC_FFT_N, s_rx.iq_swap, s_rx.q_invert, n, -(float)((int64_t)seg_lo - home), cols);
        }
        if (s_rsp) {   /* the RSP2 hops: each frame redraws the segments whose blocks have come, the rest are kept */
            static float keep[SPEC_COLS]; static int k; static uint32_t was_home; static int was_n;
            if (home != was_home || n != was_n) {
                was_home = home; was_n = n; k = 0;
                for (int i = 0; i < SPEC_COLS; ++i) keep[i] = SPEC_NO_DATA_DB;
            }
            for (int tries = 0; tries < n; ++tries) {
                const uint32_t seg_lo = tuner_seg_lo_hz(home, spec_fft_wide_seg_hz(k, n));
                if (!sim_rx_scan_iq(s, seg_lo, t_s, seg)) break;                 /* retuning: next frame */
                spec_fft_columns_wide(seg, SPEC_FFT_N, s_rx.iq_swap, s_rx.q_invert, n, -(float)((int64_t)seg_lo - home), keep);
                k = (k + 1) % n;
            }
            memcpy(cols, keep, sizeof keep);
        }
    } else if (zoom_narrow(s->zoom)) {
        const uint32_t end = atomic_load_explicit(&s_siq.head, memory_order_acquire);
        if (end >= (uint32_t)spec_fft_narrow_need(s->zoom))
            spec_fft_columns_narrow((const int16_t *)s_siq_ring, SIQ_N, end, s->zoom, s_siq.out_scale / 32768.0f, cols);
        else for (int i = 0; i < SPEC_COLS; ++i) cols[i] = SPEC_NO_DATA_DB;
    } else {
        const uint32_t lo = sim_rx_lo(s);
        const uint32_t centre = s->zoom == 2 || s->zoom == 4 ? s->freq_hz : lo;
        spec_fft_dc_reject(!s->dc_show);
        spec_fft_columns(s_snap, s_rx.iq_swap, s_rx.q_invert, s->zoom, (float)((int64_t)centre - (int64_t)lo), cols);
        if (pos) { spec_fft_peak_pos(s->zoom, (float)((int64_t)centre - (int64_t)lo), pos); have_pos = true; }   /* the monitor */
    }
    spec_fft_blank_below(cols, st->centre_hz, st->hz_per_col, SET_FREQ_MIN_HZ);   /* nothing to see below the floor */
    for (int i = 0; i < SPEC_COLS; ++i) if (cols[i] > SPEC_NO_DATA_DB) cols[i] -= to_dbm;
    return have_pos;
}

void sim_rx_status(const settings_t *s, ui_status_t *st)
{
    const float lvl = rx_take_level_db(&s_rx);
    s_level_dbfs = lvl;
    if (s_kiwi) st->smeter_dbm = sim_kiwi_rssi_dbm(s_kiwi);          /* the Kiwi's own S-meter */
    else if (!zoom_wide(s->zoom) && (!s_rsp || sim_rsp_live(s_rsp)))     /* wide, or the RSP2 hopped away: held */
        st->smeter_dbm = lvl - front_gain_db(s) - SMETER_CAL_DB;
    st->agc_gain_db = audio_proc_agc_db(&s_ap);
    st->squelch_open = audio_proc_open(&s_ap);
    st->stereo = s->mode == DM_WFM && rx_stereo_pilot(&s_rx);
    if (s->mode == DM_WFM) {
        snprintf(st->rds_ps, sizeof st->rds_ps, "%s", rds_ps(rx_rds(&s_rx)));
        snprintf(st->rds_rt, sizeof st->rds_rt, "%s", rds_rt(rx_rds(&s_rx)));
    } else st->rds_ps[0] = st->rds_rt[0] = 0;
    /* overload protection, as app/main.c (every 250 ms): RF AGC, or the manual gain backed off 3 dB
     * after clipping and given back after 3 s with 12 dB of headroom */
    s_now_ms += 250u;
    const uint32_t clips = s_clips; const float pk = s_pk;
    s_pk = 0; s_clips = 0;
    if (rf_agc_on(s)) {
        const int was = s_rfagc.gain;
        rf_agc_step(&s_rfagc, pk, clips > 40u ? clips : 0u, 250u);
        if (s_rfagc.gain != was) apply_audio(s);                      /* the squelch threshold follows the gain */
        return;
    }
    static uint32_t calm_since; static uint8_t clip_win[8], clip_wi;
    const int old = s_backoff_db;
    clip_win[clip_wi] = (uint8_t)(clips > 255u ? 255u : clips); clip_wi = (clip_wi + 1u) & 7u;
    uint32_t win = 0;
    for (int k = 0; k < 8; k++) win += clip_win[k];
    if ((clips > 40u || win >= 5u) && eff_gain(s) > 0) {
        s_backoff_db += 3; calm_since = s_now_ms;
        memset(clip_win, 0, sizeof clip_win);
    } else if (clips == 0 && pk <= 0.25f && s_backoff_db > 0) {
        if (s_now_ms - calm_since > 3000u) { s_backoff_db -= 3; if (s_backoff_db < 0) s_backoff_db = 0; calm_since = s_now_ms; }
    } else if (clips || pk > 0.25f) calm_since = s_now_ms;
    if (s_backoff_db != old) {
        apply_audio(s);
        printf("overload: IF gain %d dB (set %u, back-off %d)\n", eff_gain(s), s->rf_gain, s_backoff_db);
    }
}
