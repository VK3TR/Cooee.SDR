/* m17_voice.h — M17 voice: the stream frames' Codec 2 payload to speaker audio.
 *
 * m17_rx hands each unencrypted voice frame's 16 payload bytes to the voice callback
 * (m17_rx_set_voice_cb). This module decodes them with Codec 2 (third_party/codec2, LGPL-2.1
 * used under its GPL option) and plays them at the receiver's audio rate:
 *   data type voice:        2 x Codec 2 3200 (8 bytes, 160 samples at 8 kHz, each)
 *   data type voice + data: 1 x Codec 2 1600 (the first 8 bytes, 320 samples), then 8 data bytes
 * (M17 specification, "Stream mode": payload). The 8 kHz speech is interpolated to 16 kHz
 * (RX_FS_OUT) by a 31-tap half-band filter.
 *
 * Three contexts, each a single writer (C11 atomics, as dsp/sonde_iq.c):
 *   receiver (the M17 decoder's context): m17_voice_begin / _frame / _end;
 *   decoder (a task with about 20 KB of stack: Codec 2's 1600 decode is 17.1 KB deep and
 *   codec2_create 8.3 KB, by -fcallgraph-info=su on the M7; it makes the Codec 2 states at its
 *   first frame): m17_voice_work;
 *   audio (the audio interrupt): m17_voice_read.
 * While a transmission is in, m17_voice_read replaces the receiver's audio: the voice, or
 * silence (the FM discriminator's 4FSK buzz is muted), from m17_voice_begin until the voice
 * that was decoded has played after m17_voice_end. Playback starts once 120 ms is buffered,
 * which absorbs the frames' arrival jitter (one 40 ms frame at a time, through the decoder
 * task); after an underrun it buffers again.
 *
 * A frame whose FEC corrected more than M17V_BER_MUTE of its bits plays as silence: in the
 * host test (host/test_m17_voice) frames found in noise or by the flywheel are mostly above,
 * clean frames below.
 *
 * Memory: one heap block from m17_voice_create (about 17 KB: the rings), plus two Codec 2
 * states (codec2_create, at the first frame). Portable C11, no platform headers. GPLv3.
 */
#ifndef M17_VOICE_H
#define M17_VOICE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define M17V_FS_OUT     16000           /* output rate: RX_FS_OUT */
#define M17V_PCM_N      8192            /* output ring, samples (512 ms at 16 kHz); a power of 2 */
#define M17V_FRAMES_N   16              /* stream frames waiting for the decoder (640 ms); a power of 2 */
#define M17V_PREFILL    1920            /* 120 ms buffered before playback starts */
#define M17V_BER_MUTE   0.10f           /* a frame above this corrected-bit fraction plays as silence */
#define M17V_UP_HIST    16              /* the 8 -> 16 kHz half-band filter (31 taps): input history */

typedef struct m17_voice m17_voice_t;

typedef struct {
    uint32_t frames;                    /* stream frames received (receiver) */
    uint32_t frames_dropped;            /* the frame ring was full: the decoder fell behind */
    uint32_t frames_muted;              /* played as silence: high ber */
    uint32_t codec_frames;              /* Codec 2 frames decoded */
    uint32_t pcm_dropped;               /* output samples dropped: the ring was full */
    uint32_t underruns;                 /* playback ran dry inside a transmission */
} m17_voice_stats_t;

/* NULL if out of memory. */
m17_voice_t *m17_voice_create(void);
void   m17_voice_destroy(m17_voice_t *v);
size_t m17_voice_mem_bytes(void);       /* the heap block, without the Codec 2 states */

/* receiver context */
void m17_voice_begin(m17_voice_t *v);   /* a transmission began: mute the receiver's audio */
void m17_voice_frame(m17_voice_t *v, const uint8_t payload[16], uint8_t data_type, float ber);   /* m17_voice_cb_t */
void m17_voice_end(m17_voice_t *v);     /* it ended: play what is left, then the receiver's audio again */
bool m17_voice_pending(const m17_voice_t *v);   /* frames wait for m17_voice_work */

/* decoder context: decodes every waiting frame; returns the number decoded */
int  m17_voice_work(m17_voice_t *v);

/* audio context: true if out[0..n) was replaced (voice or silence); false: leave the audio */
bool m17_voice_read(m17_voice_t *v, float *out, size_t n);

void m17_voice_get_stats(const m17_voice_t *v, m17_voice_stats_t *st);

/* ---- exposed for tests ---- */
void m17_voice_upsample(float hist[M17V_UP_HIST], const int16_t *in, int n, int16_t *out);   /* n in, 2n out */

#endif
