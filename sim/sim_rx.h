/* sim_rx.h: the simulator's receiver: the firmware's own DSP on simulated I/Q.
 *
 * The I/Q comes from the synthetic band (sim_band.c) or a recording (sim_iqfile.c). It
 * goes through what app/main.c app_sai_block() runs: the noise blanker, the receive
 * chain (dsp/rx_chain.c: every mode, notch, WFM stereo and RDS), the 32 kHz tap for the
 * narrow views, and the audio processing (dsp/audio_proc.c: NR, AGC, EQ, squelch). The
 * panorama comes from dsp/spec_fft.c, and the S-meter from the chain's level, scaled to
 * dBm as on the radio. Portable (no SDL): the caller plays the audio. */
#ifndef SIM_RX_H
#define SIM_RX_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "settings.h"
#include "spectrum.h"
#include "ui.h"
#include "sim_iqfile.h"
#include "sim_kiwi.h"

#define SIM_RX_FRAMES 2048u             /* one SAI block (hal/hal.h SAI_FRAMES): 12.8 ms */
#define SIM_RX_AUDIO_MAX 256            /* audio samples a block gives at most (16 kHz) */

void sim_rx_init(void);
/* play a recording instead of the synthetic band: its centre frequency is the LO, gain scales it */
void sim_rx_use_file(sim_iqfile_t *f, uint32_t centre_hz, float gain);
bool sim_rx_file(void);
/* a KiwiSDR instead: it is retuned to keep the passband inside its ~12 kHz stream; the S-meter
 * shows the Kiwi's own */
void sim_rx_use_kiwi(sim_kiwi_t *k, float gain);
/* the tuner's LO for these settings (the dial minus the IF shift, or the recording's centre) */
uint32_t sim_rx_lo(const settings_t *s);

/* the settings changed (prev: what was applied before, NULL the first time) */
void sim_rx_apply(const settings_t *s, const settings_t *prev);

/* one block of I/Q at time t_s (seconds since midnight UTC) through the chain: audio at 16 kHz
 * in left/right (the same unless WFM stereo), scaled by the volume. Returns the sample count. */
size_t sim_rx_block(const settings_t *s, double t_s, float *left, float *right);

/* the last block's decoder input: the audio (16 kHz mono, before the NR and AGC; *n samples)
 * and the I/Q after the noise blanker (SIM_RX_FRAMES frames, L = Q, R = I) */
const float *sim_rx_dec_audio(size_t *n);
const int16_t *sim_rx_iq(void);

/* the panorama frame for the current view in dBm (the audio scope: relative, as on the radio) */
void sim_rx_columns(const settings_t *s, spec_t *sp, double t_s, float *cols);

/* the status the main loop shows, every 250 ms: S-meter, AGC, squelch, stereo, RDS */
void sim_rx_status(const settings_t *s, ui_status_t *st);

/* dB from dBm to dBFS for these settings (front-end gain + the S-meter calibration - attenuator) */
float sim_rx_dbfs_per_dbm(const settings_t *s);

#endif
