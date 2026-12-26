/* wwv_rx.h — the WWV / WWVH time code (NIST, Fort Collins and Kauai; 2.5, 5, 10, 15, 20
 * and 25 MHz, AM), decoded to set the clock.
 *
 * The code (NIST Special Publication 432, "WWV/WWVH Time Code"): one bit a second on a
 * 100 Hz subcarrier at 50 % modulation. Each second the subcarrier is suppressed for the
 * first 30 ms (the tick), then high for 170 ms (a 0), 470 ms (a 1) or 770 ms (a position
 * marker), then low until the next second. Markers at seconds 9, 19, 29, 39, 49 (P1-P5)
 * and 59 (P0); second 0 carries no pulse (the hole that marks the minute). The bits, BCD
 * least significant first: 2 DST, 3 leap second warning, 4-7 year units, 10-13 and 15-17
 * minutes, 20-23 and 25-26 hours, 30-33, 35-38 and 40-41 day of year, 50 UT1 sign (1 = +),
 * 51-54 year tens, 55 DST, 56-58 UT1 magnitude (0.1 s). The time is UTC at the start of
 * the frame (second 0). The 100 Hz code is on all the time, through the voice and tones.
 *
 * Here: the 32 kHz I/Q around the dial (dsp/sonde_iq.c; the receiver in AM on the carrier,
 * the decoder does not use the audio, so the filter, notch and noise reduction settings
 * do not matter) -> CIC /8 -> 4 kHz -> low-pass +-300 Hz, /4 -> 1 kHz -> envelope ->
 * the 100 Hz subcarrier's amplitude (mixed to 0 Hz, smoothed over 10 and 20 ms), divided
 * by the carrier level (fading).
 * The second: the subcarrier's level folded on our own clock's milliseconds (1000 bins,
 * averaged over about 8 s) rises 30 ms after each second begins; that edge locks the
 * seconds. Each second is then a 0, 1, marker or hole from its levels at 50-180 ms (high
 * for all but the hole), 260-460 ms (high for a 1 or a marker), 560-760 ms (a marker) and
 * 840-990 ms (low). A frame needs the marker pattern in place, the reserved bits 0 and
 * every field in range; the first time set needs two frames that agree with each other.
 * Then each good frame gives the clock's error: our clock at second 0 minus the decoded
 * time (the radio path's delay, about 3.3 ms per 1000 km, is the caller's to take off).
 * Portable C99, no allocation, no platform headers: host-tested in host/test_wwv.c. */
#ifndef WWV_RX_H
#define WWV_RX_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WWV_FS_IN 32000

typedef struct {
    int64_t utc_ms;            /* decoded: UTC at the frame's second 0 */
    int64_t offset_ms;         /* our clock at that instant minus utc_ms (+: ours is ahead) */
    int year, doy, hour, minute;
    int dut1_ds;               /* UT1 - UTC, tenths of a second */
    bool dst_now, dst_end_of_day, leap_warning;
} wwv_time_t;

/* a verified frame (after the first pair that agree, every good frame) */
typedef void (*wwv_time_fn)(const wwv_time_t *t, void *ctx);
/* a line for the screen; key != NULL: replaces the earlier line with that key */
typedef void (*wwv_text_fn)(const char *line, const char *key, void *ctx);

#define WWV_FIR 95
typedef struct {   /* 10 KB: on the heap while the decoder runs (app/main.c) */
    wwv_time_fn on_time; wwv_text_fn on_text; void *ctx;
    /* front end */
    int32_t ci1[2], ci2[2], cc1[2], cc2[2]; int cphase;      /* CIC /8, second order (I, Q) */
    float fir_h[WWV_FIR];
    float fh_i[2 * WWV_FIR], fh_q[2 * WWV_FIR]; int fpos, fphase;
    double t_us;                                             /* our clock at the next input sample */
    /* the 100 Hz detector at 1 kHz */
    int lo_k;
    float b1i[10], b1q[10]; int b1p;
    float b2i[20], b2q[20]; int b2p;
    float env_avg;
    /* seconds */
    float prof[1000];
    float cs[1001];                                          /* work space: the profile's running sums */
    int prof_n;                                              /* seconds folded in */
    int edge;                                                /* ms of our second where the subcarrier rises, -1 none */
    int edge_try, edge_try_n;                                /* a new edge must hold a few seconds */
    int lock_n;                                              /* seconds the edge has held */
    int64_t last_ms;                                         /* the previous 1 kHz sample's ms */
    int last_rel;
    double w_sum[4]; int w_n[4];                             /* window sums of this second */
    float contrast;                                          /* typical high - low, running */
    /* symbols: '0' '1' 'P' 'H' (hole) '?' */
    char sym[64]; int64_t sym_start[64]; int nsym;           /* ring of the last 64 seconds */
    uint32_t sec_count;
    /* frames */
    bool have_prev; wwv_time_t prev; uint32_t prev_sec0; bool trusted;
    int frames;                                              /* good frames decoded */
} wwv_rx_t;

void wwv_rx_init(wwv_rx_t *r, wwv_time_fn on_time, wwv_text_fn on_text, void *ctx);
/* iq: interleaved re, im (int16) at 32 kHz; t0_ms: our clock (UTC ms, may hold a fraction)
 * at iq[0]. Gaps and overlaps in t0_ms between calls are followed (the ring may drop). */
void wwv_rx_push(wwv_rx_t *r, const int16_t *iq, size_t n, double t0_ms);
/* our clock was stepped (not slewed): start the second lock again */
void wwv_rx_clock_stepped(wwv_rx_t *r);
/* status for the info strip: 0 searching, 1 seconds locked, 2 time decoded */
int  wwv_rx_state(const wwv_rx_t *r);
/* the delay of the 1 kHz chain (ms, the host test measures it): the edge comes this much
 * after the signal's */
#define WWV_DELAY_MS 27.0
#endif
