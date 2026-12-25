/* hop_meas.h — retune timing: how long after the tuner is told to move does the I/Q show the new
 * frequency, settled? (console "hoptest").
 *
 * With a steady test carrier in the I/Q band at the home frequency:
 *   1. hop_meas_find_tone() finds the carrier's offset in a snapshot (brute DFT, 78 Hz steps,
 *      then 2 Hz steps around the peak).
 *   2. The tuner hops away (the carrier leaves the band), then hop_meas_arm(); the SAI ISR feeds
 *      every block to hop_meas_block(), which mixes the carrier to 0 Hz and sums HOP_WIN-sample
 *      windows (one complex value each; ~10 instructions a sample, only while armed), and
 *      stamps each block with the cycle counter at the ISR.
 *   3. After the first block, the main loop hops back home and notes the cycle counter when it
 *      starts writing the tuner's registers.
 *   4. hop_meas_analyse(): appear = first window from which the carrier's level is within
 *      10 dB of its final level; settled = first window from which, to the end of the capture,
 *      the level is within 1 dB and the frequency (over 1 ms) within 20 Hz of final. Window times come from
 *      the block stamps (the ISR runs when a block's last sample is in), so they include the
 *      register writes and the codec's and the DMA's delay: the time from the command until the
 *      I/Q can be used.
 * Portable C11 (no platform headers): host/test_hop_meas.c drives it with synthetic I/Q.
 */
#ifndef HOP_MEAS_H
#define HOP_MEAS_H
#include <stdint.h>
#include <stdbool.h>

#define HOP_WIN     32                  /* samples a window: 0.2 ms at 160 kHz */
#define HOP_BLKS    6                   /* blocks captured (6 x 2048 = 77 ms at 160 kHz) */
#define HOP_BLK_N   2048
#define HOP_WINS    (HOP_BLKS * HOP_BLK_N / HOP_WIN)

typedef struct {
    volatile int nblk;                  /* blocks captured; armed while < HOP_BLKS */
    volatile bool armed;
    int iq_swap, q_invert;              /* as rx_chain: L slot = Q, R slot = I */
    float rot_re, rot_im;               /* per-sample rotation by -f */
    float ph_re, ph_im;
    float w_re[HOP_WINS], w_im[HOP_WINS];
    uint32_t blk_cyc[HOP_BLKS];
} hop_meas_t;

typedef struct {
    float appear_ms, settle_ms;         /* from the start of the tuner write; < 0: never */
    float final_db, final_hz;           /* level (dBFS of a full-scale carrier) and frequency error at the end */
    float pre_db;                       /* level before the hop back (the carrier absent) */
} hop_result_t;

/* Strongest carrier in n frames (SAI order, L = Q, R = I) with |f| in [min_hz, max_hz]; returns its level
 * in dB over the median of the searched bins, and the offset in *f_hz. */
float hop_meas_find_tone(const int16_t *iq, int n, int iq_swap, int q_invert, float fs, float min_hz, float max_hz, float *f_hz);
void  hop_meas_arm(hop_meas_t *h, float f_hz, float fs, int iq_swap, int q_invert);
void  hop_meas_block(hop_meas_t *h, const int16_t *iq, uint32_t frames, uint32_t cyc);   /* ISR */
bool  hop_meas_done(const hop_meas_t *h);
/* window k (0..HOP_WINS-1): end time (ms from cyc_hop), level (dBFS), frequency (Hz, from the phase step) */
void  hop_meas_window(const hop_meas_t *h, int k, uint32_t cyc_hop, float cpu_hz, float fs, float *ms, float *db, float *hz);
/* cyc_hop: cycle counter when the tuner write starts; cpu_hz: cycle counter rate */
void  hop_meas_analyse(const hop_meas_t *h, uint32_t cyc_hop, float cpu_hz, float fs, hop_result_t *r);
#endif
