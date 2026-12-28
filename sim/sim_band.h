/* sim_band.h: the simulator's synthetic band as I/Q (portable, no SDL).
 *
 * Makes the 160 kHz I/Q the tuner would deliver at a given LO: noise that rises toward
 * the low bands, and signals at fixed frequencies, each a real waveform the firmware's
 * receive chain can demodulate:
 *   - broadcast AM on medium and short wave (music or talk), WFM on 87.7-108 MHz
 *     (music, 19 kHz stereo pilot), NFM repeaters on 2 m and 70 cm;
 *   - amateur CW (Morse at 14-28 WPM), SSB voices (LSB below 10 MHz), FT8 and FT4
 *     style 8-FSK / 4-FSK in their slots (random symbols: not decodable messages);
 *   - sparse steady carriers everywhere.
 * The voices are synthetic (a pitch, its harmonics shaped by two moving formants, in
 * syllables): they sound like speech, but there are no words.
 * Levels are in dBm at the antenna; the caller gives the front-end gain that turns
 * dBm into dBFS (app/main.c: dBFS = dBm + front gain + SMETER_CAL_DB). */
#ifndef SIM_BAND_H
#define SIM_BAND_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SIM_FS 160000                   /* I/Q rate (dsp/rx_chain.h RX_FS_IN) */

/* Fill frames of stereo int16 I/Q (L = Q, R = I, as the SAI delivers it) for a tuner LO
 * at lo_hz, starting at time t0_s (seconds since midnight UTC; the FT8 slots follow it).
 * dbfs_per_dbm: dBFS = dBm + this. The signals keep their phase from one call to the next
 * (a continuous stream). stateless: a separate snapshot (the wide view's other LOs) that
 * leaves the stream's state alone. Returns the number of samples clipped at full scale. */
uint32_t sim_band_iq(double lo_hz, double t0_s, float dbfs_per_dbm, int16_t *lr, size_t frames, bool stateless);

/* the signals between a and b Hz (for tests and tools): kind, carrier or dial frequency, level */
typedef enum { SIM_SIG_CARRIER, SIM_SIG_AM_MUSIC, SIM_SIG_AM_TALK, SIM_SIG_USB, SIM_SIG_LSB, SIM_SIG_CW,
               SIM_SIG_FT8, SIM_SIG_FT4, SIM_SIG_NFM, SIM_SIG_WFM, SIM_SIG_WSPR, SIM_SIG_RTTY } sim_sig_kind_t;
typedef struct { sim_sig_kind_t kind; double hz; float dbm; } sim_sig_t;
int sim_band_find(double a, double b, sim_sig_t *out, int max);

/* The digital signals of an FT8, FT4 or WSPR window (dial at dial_hz, USB) in the slot that holds
 * time t: audio frequency, level and message. The messages are real (the firmware's encoders),
 * between made-up stations with "0" prefixes, which no country uses. Returns the count. */
typedef struct { float audio_hz; float dbm; char text[40]; } sim_dig_t;
int sim_band_digital(double dial_hz, sim_sig_kind_t kind, double t, sim_dig_t *out, int max);

/* The RTTY message the signal at hz sends (45.45 Bd, 170 Hz, mark the upper tone), "" if none */
const char *sim_band_rtty_text(double hz);

/* Morse keying of the CW signal at hz: key down at time t? (for tests) */
bool sim_band_cw_key(double hz, double t);

/* the signals' state: forget it (a big retune) */
void sim_band_reset(void);

/* the noise density at hz, dBm per Hz */
double sim_band_noise_dbm_hz(double hz);

#endif
