/* sim_dec.h: the simulator's decoders.
 *
 * Every decoder of the default firmware build (not CW-DEEP and RTTY-DEEP, which need
 * make NN=1) runs on the receiver's output as on the radio: the 16 kHz audio before the
 * NR, the 32 kHz I/Q taps (SONDE, POCSAG, AIS, M17, ISM, WWV) and the 160 kHz tap (MESH,
 * wide ISM). The glue (start, callbacks, decode lines, info strip) follows app/main.c:
 * the functions keep their names there, so a change to one can be carried to the other.
 *
 * The decoders run on their own thread, so a long FT8 or WSPR decode does not hold up the
 * screen or the sound. The UI is not thread-safe: the main loop holds sim_ui_lock() while
 * it uses the UI, and the decoders take it for each UI call. */
#ifndef SIM_DEC_H
#define SIM_DEC_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "settings.h"
#include "spectrum.h"
#include "ui.h"

/* st, sp: the main loop's status and panorama (the decoders write the info strip, the busy
 * flag and the RTTY guides into them, under the UI lock) */
void sim_dec_init(ui_status_t *st, spec_t *sp);
void sim_dec_stop(void);

/* recursive: the decoder thread may hold it around a call that takes it again */
void sim_ui_lock(void);
void sim_ui_unlock(void);

/* the settings changed (or the first time): restarts the decoder when app/main.c would,
 * and moves the I/Q taps to the dial. lo_hz: the tuner's LO. The monitor (sim_radio_monitor)
 * goes with the settings: while it holds its rows no decoder runs. */
void sim_dec_apply(const settings_t *s, uint32_t lo_hz);

/* one block from the receiver: the decoders' audio (16 kHz mono, before the NR), the I/Q
 * after the noise blanker (L = Q, R = I), and the radio's UTC at the block's end */
void sim_dec_feed(const float *audio, size_t n, const int16_t *iq, size_t frames, int64_t utc_end_ms);

/* M17 voice: an M17 transmission replaces the receiver's audio (16 kHz mono, after the NR and
 * AGC) with its decoded voice, or silence while one runs; otherwise it leaves it */
void sim_dec_m17_voice(float *audio, size_t n);

/* the decoder thread has nothing queued (for tests: the decodes so far are all in) */
bool sim_dec_idle(void);

#endif
