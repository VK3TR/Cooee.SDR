/* rade_web.c: a small receive-only interface to rade_c (FreeDV RADE v1 and v2), built into
 * web/rade.wasm by tools/rade_web/build.sh for the browser page (web/index.html).
 *
 * Part of Cooee SDR, GPL v3. rade_c (BSD 2-clause, Peter B Marks / FreeDV) and Opus with
 * FARGAN (BSD 3-clause, Xiph.Org and contributors) are linked in; the receive loop follows
 * rade_c's src/rade_rx_wav.c.
 *
 * Built as a standalone WebAssembly module (no Emscripten JavaScript), so the page loads it
 * with WebAssembly.instantiate and a few stub imports. The page passes 8 kHz real modem
 * audio (the radio's USB audio, resampled) and receives 16 kHz speech.
 *
 *   rw_open(v2)       1 = ready; v2: 0 RADE v1, 1 RADE v2
 *   rw_in()           buffer for up to RW_IN_MAX 8 kHz samples (float, about +-1)
 *   rw_process(n)     take n samples from rw_in(); returns the number of speech samples
 *                     now in rw_out() (16 kHz, float +-1), replaced on every call
 *   rw_sync() rw_snr() rw_freq() rw_mistune() rw_eoo()   receiver state, see below
 *   rw_close()
 */
#include "config.h"                          /* Opus build configuration, as rade_rx_wav.c */
#include <stdlib.h>
#include <string.h>
#include <emscripten/emscripten.h>
#include "rade_api.h"
#include "rade_dsp.h"
#include "fargan.h"
#include "lpcnet.h"

#define RW_IN_MAX   4096                     /* 0.5 s at 8 kHz in one call */
/* Each modem frame (v1: 960 input samples, 120 ms) gives 12 feature frames of 160
 * speech samples, so one call gives at most about 2 * n + one frame of speech. */
#define RW_OUT_MAX  (2 * RW_IN_MAX + 8 * 1920)

static struct rade *s_r;
static FARGANState  s_fargan;
static int          s_ready, s_cont_n, s_sync, s_eoo, s_mistune;
static float        s_cont[5 * NB_TOTAL_FEATURES];
static float        s_in[RW_IN_MAX], s_out[RW_OUT_MAX];
static RADE_COMP   *s_q;                     /* modem samples waiting for a full rade_nin() */
static int          s_qn, s_qcap;
static float       *s_feat;

EMSCRIPTEN_KEEPALIVE float *rw_in(void)  { return s_in; }
EMSCRIPTEN_KEEPALIVE float *rw_out(void) { return s_out; }

EMSCRIPTEN_KEEPALIVE void rw_close(void)
{
    if (s_r) { rade_close(s_r); rade_finalize(); }
    free(s_q); free(s_feat);
    s_r = NULL; s_q = NULL; s_feat = NULL; s_qn = s_qcap = 0;
}

EMSCRIPTEN_KEEPALIVE int rw_open(int v2)
{
    rw_close();
    rade_initialize();
    s_r = rade_open("(built-in weights)", RADE_VERBOSE_0 | (v2 ? RADE_MODE_V2 : 0));
    if (!s_r) { rade_finalize(); return 0; }
    s_qcap = rade_nin_max(s_r) + RW_IN_MAX;
    s_q = malloc((size_t)s_qcap * sizeof *s_q);
    s_feat = malloc((size_t)rade_n_features_in_out(s_r) * sizeof *s_feat);
    if (!s_q || !s_feat) { rw_close(); return 0; }
    fargan_init(&s_fargan);
    s_ready = s_cont_n = s_sync = s_eoo = s_mistune = 0;
    return 1;
}

/* One 10 ms feature frame to speech. FARGAN first needs five frames to warm up
 * (fargan_cont), as rade_rx_wav.c does; those give no speech. */
static int synth(const float *feat, float *out)
{
    if (!s_ready) {
        memcpy(&s_cont[s_cont_n * NB_TOTAL_FEATURES], feat, NB_TOTAL_FEATURES * sizeof(float));
        if (++s_cont_n < 5) return 0;
        float packed[5 * NB_FEATURES], zeros[FARGAN_CONT_SAMPLES];
        for (int i = 0; i < 5; ++i)
            memcpy(&packed[i * NB_FEATURES], &s_cont[i * NB_TOTAL_FEATURES], NB_FEATURES * sizeof(float));
        memset(zeros, 0, sizeof zeros);
        fargan_cont(&s_fargan, zeros, packed);
        s_ready = 1;
        return 0;
    }
    fargan_synthesize(&s_fargan, out, feat);
    return LPCNET_FRAME_SIZE;
}

EMSCRIPTEN_KEEPALIVE int rw_process(int n)
{
    if (!s_r || n < 0) return 0;
    if (n > RW_IN_MAX) n = RW_IN_MAX;
    /* Real audio as I/Q with imag 0: the carriers are at 1062-1875 Hz and the
     * mirror at negative frequencies is rejected by the OFDM correlators
     * (rade_rx_wav.c). */
    for (int i = 0; i < n; ++i) { s_q[s_qn].real = s_in[i]; s_q[s_qn].imag = 0.0f; ++s_qn; }
    int nout = 0, used = 0;
    for (;;) {
        const int nin = rade_nin(s_r);
        if (s_qn - used < nin) break;
        int has_eoo = 0;
        const int nf = rade_rx(s_r, s_feat, &has_eoo, NULL, &s_q[used]);
        used += nin;
        if (has_eoo) ++s_eoo;
        s_mistune = rade_mistune(s_r);
        const int sync = rade_sync(s_r);
        if (s_sync && !sync) { fargan_init(&s_fargan); s_ready = s_cont_n = 0; }   /* a new over warms up again */
        s_sync = sync;
        for (int f = 0; f + RADE_NB_TOTAL_FEATURES <= nf; f += RADE_NB_TOTAL_FEATURES)
            if (nout + LPCNET_FRAME_SIZE <= RW_OUT_MAX) nout += synth(&s_feat[f], &s_out[nout]);
    }
    memmove(s_q, &s_q[used], (size_t)(s_qn - used) * sizeof *s_q);
    s_qn -= used;
    return nout;
}

EMSCRIPTEN_KEEPALIVE int   rw_sync(void)    { return s_sync; }                       /* 1: in sync */
EMSCRIPTEN_KEEPALIVE float rw_snr(void)     { return s_r ? rade_snrdB_3k_est(s_r) : 0; }   /* dB in 3 kHz */
EMSCRIPTEN_KEEPALIVE float rw_freq(void)    { return s_r ? rade_freq_offset(s_r) : 0; }    /* Hz */
EMSCRIPTEN_KEEPALIVE int   rw_mistune(void) { return s_mistune; }    /* v2: +1 tuned too high, -1 too low */
EMSCRIPTEN_KEEPALIVE int   rw_eoo(void)     { return s_eoo; }        /* ends of over seen */
