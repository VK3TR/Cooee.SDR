/* sim_kiwi.h: a KiwiSDR as the simulator's tuner (portable, POSIX sockets and threads).
 *
 * The KiwiSDR's own protocol (as its web page and kiwiclient use it): a WebSocket to
 * ws://host:port/<time>/SND, "SET auth", then "SET mod=iq ... freq=<kHz>". Its I/Q stream
 * (about 12 kHz wide, 16-bit, big-endian) is resampled to 160 kHz for the receiver. The
 * rate follows the stream: the read position speeds up or slows down by up to 0.5 % to
 * keep about 0.4 s buffered. The Kiwi's S-meter (dBm) comes with each frame.
 *
 * Plain ws:// only (no TLS). The Kiwi covers 0-30 MHz. A retune flushes the buffer; the
 * samples still in flight (the network delay, about 0.1-0.5 s) play at the new LO. */
#ifndef SIM_KIWI_H
#define SIM_KIWI_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct sim_kiwi sim_kiwi_t;

/* connect (blocks up to ~5 s) and start the stream; NULL with the reason in err.
 * gain_db < 0: the Kiwi's AGC; else its manual gain in dB. */
sim_kiwi_t *sim_kiwi_open(const char *host, int port, const char *password, int gain_db, char *err, size_t errlen);
void        sim_kiwi_close(sim_kiwi_t *k);

/* the I/Q centre (Hz); sent at once (the stream starts when the Kiwi has said its rate) */
void        sim_kiwi_tune(sim_kiwi_t *k, uint32_t centre_hz);
uint32_t    sim_kiwi_centre(const sim_kiwi_t *k);
/* the stream's half-width in Hz (0 until the Kiwi has said its rate) */
float       sim_kiwi_half_bw(const sim_kiwi_t *k);

/* the next frames at 160 kHz (L = Q, R = I), scaled by gain. Silence (a little noise) while
 * nothing is buffered. Returns the frames that came from the stream. */
size_t      sim_kiwi_read(sim_kiwi_t *k, float gain, int16_t *lr, size_t frames);

/* the Kiwi's S-meter (dBm), its sample rate (0 until known), and a one-line state:
 * "connecting", "12000 Hz, 0.40 s buffered", or why it stopped */
float       sim_kiwi_rssi_dbm(const sim_kiwi_t *k);
double      sim_kiwi_rate(const sim_kiwi_t *k);
bool        sim_kiwi_ok(const sim_kiwi_t *k);
void        sim_kiwi_state(sim_kiwi_t *k, char *out, size_t n);

/* "host", "host:port", "http://host:port/..." -> host, port (8073 if none) */
bool        sim_kiwi_parse(const char *spec, char *host, size_t hn, int *port);

#endif
