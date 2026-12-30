/* sim_rsp.h: an SDRplay RSP2 on USB as the simulator's tuner.
 *
 * The RSP2 runs at 2.56 MS/s, zero IF, 200 kHz IF filter, decimated by 16 in the SDRplay API:
 * 160 kHz complex, the radio's own I/Q rate (RX_FS_IN), so the firmware's DSP takes it as it
 * comes. The simulator tunes it where the radio tunes its MSi001: the LO the firmware chooses
 * (12 kHz below the dial at 1x, tuner_lo_hz()), and it hops it for each scan step and each
 * wide-view segment as the radio does.
 *
 * Two parts. This file's core is portable (POSIX threads, no SDRplay code): the buffer between
 * the API's stream thread and the receiver, the retunes and hops, and the gain mapping; the
 * host tests drive it through sim_rsp_core() and sim_rsp_feed(). sim_rsp_api.c opens the
 * device through the SDRplay API (v3), loaded at run time with dlopen(): the simulator builds
 * and runs without it, and --rsp then says why it cannot start.
 *
 * Gain: the firmware's IF gain (settings RF GAIN, the RF AGC and the overload back-off, all as
 * on the radio) sets the RSP2's IF gain reduction, 59 - gain dB, limited to the API's 20-59 dB
 * (so at most 39 dB of IF gain). The LNA, mixer and attenuator reductions the settings ask for
 * pick the RSP2 LNA state nearest in dB. The S-meter keeps the radio's calibration: on the RSP2
 * it reads only roughly right. */
#ifndef SIM_RSP_H
#define SIM_RSP_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SIM_RSP_FS        160000u        /* the stream's rate: 2.56 MS/s / 16 */
#define SIM_RSP_SETTLE    480u           /* frames dropped after a retune takes effect (3 ms) */
#define SIM_RSP_PRIME     4800u          /* frames held before the receiver reads (30 ms: the API's bursts) */
#define SIM_RSP_HIGH      32000u         /* past this (0.2 s) the oldest are dropped back to PRIME */
#define SIM_RSP_RETUNE_TIMEOUT 32000u    /* frames to wait for the API's "retuned" flag (0.2 s) */
#define SIM_RSP_HOME_AFTER 24u           /* receiver reads with no hop before the tuner goes home (0.3 s) */

typedef enum { SIM_RSP_ANT_A, SIM_RSP_ANT_B, SIM_RSP_ANT_HIZ } sim_rsp_ant_t;

typedef struct sim_rsp sim_rsp_t;

/* the device side: retune and set the gains (sim_rsp_api.c, or a test's stand-in). Called from
 * the receiver's thread, never from the stream thread. */
typedef struct {
    bool (*set_freq)(void *ctx, uint32_t hz);
    bool (*set_gain)(void *ctx, int grdb, int lna_state);
    void (*close)(void *ctx);
} sim_rsp_ops_t;

/* open the first RSP2 (serial NULL) or the one with that serial; NULL with the reason in err */
sim_rsp_t  *sim_rsp_open(const char *serial, sim_rsp_ant_t ant, uint32_t lo_hz, char *err, size_t errlen);
void        sim_rsp_close(sim_rsp_t *r);

/* the core alone, for tests and for sim_rsp_api.c: ops/ctx do the device side */
sim_rsp_t  *sim_rsp_core(const sim_rsp_ops_t *ops, void *ctx, sim_rsp_ant_t ant, uint32_t lo_hz);
/* the stream thread: n frames as the API gives them. rf_changed: the API's flag that the last
 * retune is in effect from this block on */
void        sim_rsp_feed(sim_rsp_t *r, const int16_t *xi, const int16_t *xq, size_t n, bool rf_changed);
/* device events: an overload (true/false), or the device gone */
void        sim_rsp_event_overload(sim_rsp_t *r, bool on);
void        sim_rsp_event_removed(sim_rsp_t *r);

/* the receiver's LO: the tuner goes there now, or when a scan or the wide view stops hopping */
void        sim_rsp_tune(sim_rsp_t *r, uint32_t lo_hz);
/* the firmware's gains: IF gain (dB) and the front-end reduction asked for (LNA + mixer +
 * attenuator, dB) at the frequency hz. Sent only when they change. */
void        sim_rsp_gain(sim_rsp_t *r, int if_gain_db, float reduce_db, uint32_t hz);

/* the receiver's next frames at its LO (L = Q, R = I, scaled by gain): zeros while the tuner is
 * retuning, hopped away or still filling its 30 ms. Returns the frames from the stream. */
size_t      sim_rsp_read(sim_rsp_t *r, float gain, int16_t *lr, size_t frames);
/* a block of frames at lo_hz for a scan step or a wide-view segment: the first call retunes;
 * true (seg filled) once the frames after the retune have come. The tuner stays at lo_hz until
 * the next hop, or until the receiver has read SIM_RSP_HOME_AFTER blocks with no hop. */
bool        sim_rsp_hop(sim_rsp_t *r, uint32_t lo_hz, float gain, int16_t *seg, size_t frames);

/* where the tuner is now (its last retune in effect), and whether it is the receiver's LO */
uint32_t    sim_rsp_tuned(const sim_rsp_t *r);
bool        sim_rsp_ok(const sim_rsp_t *r);
/* the RSP2 is the receiver's clock: true while it streams at the receiver's LO but has not yet
 * delivered the next frames (or the 30 ms after a gap); false when hopped away or retuning, where
 * the caller paces itself */
bool        sim_rsp_waiting(sim_rsp_t *r, size_t frames);
/* whether the receiver's last read had frames from the stream (not hopped away, retuning or filling) */
bool        sim_rsp_live(sim_rsp_t *r);
/* "160 kHz, 31 ms buffered, retune 25 ms", "overload", or why it stopped; counts of the receiver's gaps
 * (underruns), of frames dropped for lag, and of overload events */
void        sim_rsp_state(sim_rsp_t *r, char *out, size_t n);
void        sim_rsp_counts(sim_rsp_t *r, uint32_t *underruns, uint32_t *dropped, uint32_t *overloads);

/* the API's IF gain reduction for the firmware's IF gain, and the RSP2 LNA state nearest to
 * reduce_db at hz (the RSP2 tables from the SDRplay API specification, Hi-Z port separate) */
int         sim_rsp_grdb(int if_gain_db);
int         sim_rsp_lna_state(uint32_t hz, bool hiz, float reduce_db);
/* "a", "b", "hiz" (any case) */
bool        sim_rsp_parse_ant(const char *s, sim_rsp_ant_t *ant);

#endif
