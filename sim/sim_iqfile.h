/* sim_iqfile.h: an I/Q recording (WAV) as the simulator's tuner (portable, no SDL).
 *
 * A two-channel WAV (I left, Q right, as SDR programs record them), 16-bit PCM or 32-bit
 * float, at any rate. It is resampled to 160 kHz (a windowed-sinc low-pass at 0.45 of
 * the lower rate) and loops at its end. The recording's centre frequency is the LO: it
 * cannot be retuned, so the dial moves inside the recorded band (+-80 kHz at most). */
#ifndef SIM_IQFILE_H
#define SIM_IQFILE_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct sim_iqfile sim_iqfile_t;

/* NULL on failure, with the reason in err */
sim_iqfile_t *sim_iqfile_open(const char *path, char *err, size_t errlen);
void          sim_iqfile_close(sim_iqfile_t *f);
uint32_t      sim_iqfile_rate(const sim_iqfile_t *f);
double        sim_iqfile_seconds(const sim_iqfile_t *f);
/* the next frames at 160 kHz, as the SAI delivers them (L = Q, R = I), scaled by gain */
void          sim_iqfile_read(sim_iqfile_t *f, float gain, int16_t *lr, size_t frames);
/* a centre frequency in the file name (SDR# "..._14074000Hz_...", or "..._14.074MHz...", "..._7074kHz..."),
 * 0 if none */
uint32_t      sim_iqfile_name_hz(const char *path);

#endif
