/* m17_voice.c — see m17_voice.h */
#include "m17_voice.h"
#include "codec2.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum { RS_IDLE = 0, RS_BUFFER, RS_PLAY };
enum { DT_VOICE = 2, DT_VOICE_DATA = 3 };       /* m17_rx.h M17_DT_* */

typedef struct { uint8_t pl[16]; uint8_t dt; uint8_t mute; } vframe_t;

struct m17_voice {
    /* receiver -> decoder */
    vframe_t fr[M17V_FRAMES_N];
    atomic_uint fr_w, fr_r;             /* free-running counts; w by the receiver, r by the decoder */
    atomic_bool active;                 /* a transmission is in (receiver) */
    /* decoder */
    struct CODEC2 *c3200, *c1600;       /* made by the decoder at its first frame: codec2_create needs 8.3 KB of stack */
    bool codec_failed;
    float hist[M17V_UP_HIST];
    /* decoder -> audio */
    int16_t pcm[M17V_PCM_N];
    atomic_uint pcm_w, pcm_r;           /* w by the decoder, r by the audio context */
    /* audio */
    int rs;
    m17_voice_stats_t st;
};

/* Codec 2 built with __EMBEDDED__ (third_party/codec2/src/debug_alloc.h) asks for these */
void *codec2_malloc(size_t size);
void *codec2_calloc(size_t nmemb, size_t size);
void codec2_free(void *ptr);
void *codec2_malloc(size_t size) { return malloc(size); }
void *codec2_calloc(size_t nmemb, size_t size) { return calloc(nmemb, size); }
void codec2_free(void *ptr) { free(ptr); }

size_t m17_voice_mem_bytes(void) { return sizeof(m17_voice_t); }

m17_voice_t *m17_voice_create(void)
{
    return calloc(1, sizeof(m17_voice_t));
}

void m17_voice_destroy(m17_voice_t *v)
{
    if (!v) return;
    if (v->c3200) codec2_destroy(v->c3200);
    if (v->c1600) codec2_destroy(v->c1600);
    free(v);
}

/* ---------------------------------------------------------------- receiver */
void m17_voice_begin(m17_voice_t *v) { atomic_store_explicit(&v->active, true, memory_order_release); }
void m17_voice_end(m17_voice_t *v) { atomic_store_explicit(&v->active, false, memory_order_release); }

void m17_voice_frame(m17_voice_t *v, const uint8_t payload[16], uint8_t data_type, float ber)
{
    if (data_type != DT_VOICE && data_type != DT_VOICE_DATA) return;
    v->st.frames++;
    if (!atomic_load_explicit(&v->active, memory_order_relaxed))
        atomic_store_explicit(&v->active, true, memory_order_release);   /* a frame without begin */
    const unsigned w = atomic_load_explicit(&v->fr_w, memory_order_relaxed);
    if (w - atomic_load_explicit(&v->fr_r, memory_order_acquire) >= M17V_FRAMES_N) { v->st.frames_dropped++; return; }
    vframe_t *f = &v->fr[w & (M17V_FRAMES_N - 1)];
    memcpy(f->pl, payload, 16);
    f->dt = data_type;
    f->mute = ber > M17V_BER_MUTE;
    atomic_store_explicit(&v->fr_w, w + 1, memory_order_release);
}

bool m17_voice_pending(const m17_voice_t *v)
{
    return atomic_load_explicit(&v->fr_w, memory_order_acquire) != atomic_load_explicit(&v->fr_r, memory_order_relaxed);
}

/* ---------------------------------------------------------------- decoder */
/* The even taps of a 31-tap half-band low-pass (cutoff 4 kHz at 16 kHz, -6 dB there; sinc
 * times a Blackman window, the even taps scaled to sum to 1): h[2k], k = 0..15. The odd taps
 * are 0 but the centre, h[15] = 1 (with the x2 interpolation gain). Response: 0 dB to 2 kHz,
 * -1.0 dB at 3.4 kHz, -19 dB at 4.6 kHz, below -35 dB from 5 kHz. Computed by
 * h = sinc((2k - 15) / 2) * (0.42 - 0.5 cos(2 pi 2k / 30) + 0.08 cos(4 pi 2k / 30)). */
static const float UP_H[M17V_UP_HIST] = {
    0.000000000f, 0.000820653f, -0.004460612f, 0.014201846f, -0.035834393f, 0.080215579f, -0.180215516f, 0.625272443f,
    0.625272443f, -0.180215516f, 0.080215579f, -0.035834393f, 0.014201846f, -0.004460612f, 0.000820653f, 0.000000000f };

static int16_t sat16(float x) { return (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : (int)(x + (x < 0 ? -0.5f : 0.5f))); }

void m17_voice_upsample(float hist[M17V_UP_HIST], const int16_t *in, int n, int16_t *out)
{
    for (int i = 0; i < n; ++i) {
        memmove(hist + 1, hist, (M17V_UP_HIST - 1) * sizeof hist[0]);   /* hist[k] = x[n - k] */
        hist[0] = in[i];
        float y = 0;
        for (int k = 0; k < M17V_UP_HIST; ++k) y += UP_H[k] * hist[k];
        out[2 * i] = sat16(y);
        out[2 * i + 1] = sat16(hist[7]);   /* the centre tap: x[n - 7], 15 samples of 16 kHz late like y */
    }
}

static void pcm_put(m17_voice_t *v, const int16_t *s, int n)
{
    const unsigned w = atomic_load_explicit(&v->pcm_w, memory_order_relaxed);
    const unsigned used = w - atomic_load_explicit(&v->pcm_r, memory_order_acquire);
    if (used + (unsigned)n > M17V_PCM_N) { v->st.pcm_dropped += (uint32_t)n; return; }
    for (int i = 0; i < n; ++i) v->pcm[(w + (unsigned)i) & (M17V_PCM_N - 1)] = s[i];
    atomic_store_explicit(&v->pcm_w, w + (unsigned)n, memory_order_release);
}

int m17_voice_work(m17_voice_t *v)
{
    int done = 0;
    if (!v->c3200 && !v->codec_failed) {
        v->c3200 = codec2_create(CODEC2_MODE_3200);
        v->c1600 = codec2_create(CODEC2_MODE_1600);
        v->codec_failed = !v->c3200 || !v->c1600;      /* no heap: every frame plays as silence */
    }
    for (;;) {
        const unsigned r = atomic_load_explicit(&v->fr_r, memory_order_relaxed);
        if (r == atomic_load_explicit(&v->fr_w, memory_order_acquire)) break;
        const vframe_t *f = &v->fr[r & (M17V_FRAMES_N - 1)];
        int16_t sp[320], up[640];       /* one 40 ms frame: 320 samples at 8 kHz, 640 at 16 kHz */
        if (f->mute || v->codec_failed) {
            memset(up, 0, sizeof up);
            memset(v->hist, 0, sizeof v->hist);
            v->st.frames_muted++;
        } else if (f->dt == DT_VOICE) {
            codec2_decode(v->c3200, sp, f->pl);           /* 20 ms each */
            codec2_decode(v->c3200, sp + 160, f->pl + 8);
            v->st.codec_frames += 2;
            m17_voice_upsample(v->hist, sp, 320, up);
        } else {
            codec2_decode(v->c1600, sp, f->pl);           /* 40 ms; the other 8 bytes are data */
            v->st.codec_frames++;
            m17_voice_upsample(v->hist, sp, 320, up);
        }
        pcm_put(v, up, 640);
        atomic_store_explicit(&v->fr_r, r + 1, memory_order_release);   /* after its audio: the reader sees no gap */
        done++;
    }
    return done;
}

/* ---------------------------------------------------------------- audio */
bool m17_voice_read(m17_voice_t *v, float *out, size_t n)
{
    const bool active = atomic_load_explicit(&v->active, memory_order_acquire);
    const bool more = m17_voice_pending(v);
    const unsigned r = atomic_load_explicit(&v->pcm_r, memory_order_relaxed);
    const unsigned have = atomic_load_explicit(&v->pcm_w, memory_order_acquire) - r;
    if (!active && !more && !have) {    /* nothing in and nothing left: the receiver's audio */
        v->rs = RS_IDLE;
        return false;
    }
    if (v->rs == RS_IDLE) v->rs = RS_BUFFER;
    if (v->rs == RS_BUFFER) {
        if (have >= M17V_PREFILL || (have && !active && !more)) v->rs = RS_PLAY;   /* or a tail shorter than that */
        else { memset(out, 0, n * sizeof out[0]); return true; }
    }
    size_t k = have < n ? have : n;
    for (size_t i = 0; i < k; ++i) out[i] = v->pcm[(r + (unsigned)i) & (M17V_PCM_N - 1)] * (1.0f / 32768.0f);
    for (size_t i = k; i < n; ++i) out[i] = 0;
    atomic_store_explicit(&v->pcm_r, r + (unsigned)k, memory_order_release);
    if (k < n && (active || more)) { v->rs = RS_BUFFER; v->st.underruns++; }   /* ran dry inside a transmission */
    return true;
}

void m17_voice_get_stats(const m17_voice_t *v, m17_voice_stats_t *st) { *st = v->st; }
