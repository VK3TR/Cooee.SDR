/* spec_fft.h — panorama FFT: 2048 complex IQ frames @160 kHz (78 Hz/bin) -> SPEC_COLS
 * columns (dB), peak-hold within a column. Column SPEC_COLS/2 = LO + centre_hz. The firmware
 * passes 0 at x1 (the whole I/Q band fills the screen, the dial marker sits off centre
 * by the IF shift) and dial - LO at x2/x4 (the tuned frequency in the middle).
 * Zoom 1/2/4 = 160/80/40 kHz span (stock "spectrum magnification 1x/2x/4x"). Wide views: n segments of
 * SPEC_WIDE_STEP_HZ, one I/Q block each at its own LO (spec_fft_columns_wide).
 * Columns outside the +-80 kHz I/Q band read SPEC_NO_DATA_DB. */
#ifndef SPEC_FFT_H
#define SPEC_FFT_H
#include <stdint.h>
#define SPEC_FFT_N    2048
#define SPEC_COLS     380
#define SPEC_NO_DATA_DB (-140.0f)
void  spec_fft_init(void);
/* iq: SPEC_FFT_N stereo int16 frames as delivered by the SAI (L=Q, R=I). */
void  spec_fft_columns(const int16_t *iq, int iq_swap, int q_invert, int zoom, float centre_hz, float *col_db);
/* after spec_fft_columns (the same zoom and centre): where each column's strongest bin is,
 * refined between bins, in 1/127 of a column from the column's middle (-127..127: a peak
 * can lie a little outside its column, whose first bin is on its edge; 3.3 Hz at x1). A column is
 * the strongest of ~5 bins (78 Hz each, 421 Hz a column at x1), so this gives a carrier's
 * frequency to a few Hz where the columns alone gave it to 100-200 Hz (the signal monitor). */
void  spec_fft_peak_pos(int zoom, float centre_hz, int8_t *pos);
/* Wide view: segs x SPEC_WIDE_STEP_HZ centred on the home LO (segs <= SPEC_WIDE_SEGS_MAX), each
 * segment an I/Q block (n frames, n <= SPEC_FFT_N; a shorter one is zero-padded) taken at its own LO,
 * spec_fft_wide_seg_hz(k, segs) from home (4 segments: -180, -60, +60, +180 kHz). Only +-60 kHz
 * of each block is used: the codec's anti-alias filter folds signals 80-88 kHz out back into the
 * band's outer 8 kHz only 13-28 dB down (bench, console iqshape); from 90 kHz out, > 55 dB.
 * One segment: centre_hz = -spec_fft_wide_seg_hz(k, segs) (the view's centre from that block's LO); only
 * the columns within +-STEP/2 of that LO are written, the others are left as they are. */
#define SPEC_WIDE_SEGS_MAX 8
#define SPEC_WIDE_STEP_HZ  120000
#define spec_fft_wide_seg_hz(k, segs) ((2 * (k) - ((segs) - 1)) * (SPEC_WIDE_STEP_HZ / 2))
void  spec_fft_columns_wide(const int16_t *iq, int n, int iq_swap, int q_invert, int segs, float centre_hz, float *col_db);
/* columns that start below min_hz read SPEC_NO_DATA_DB (blank; the auto scale skips them).
 * Column c's lower edge is centre_hz + (c - SPEC_COLS/2) * hz_per_col, as in every RF view.
 * Below the dial's floor the I/Q holds only images and the tuner's own low-frequency noise. */
void  spec_fft_blank_below(float *col_db, double centre_hz, float hz_per_col, double min_hz);
/* start learning the DC hump again (the view changed) */
void  spec_fft_dc_relearn(void);
float spec_fft_hz_per_col(int zoom);   /* zoom 1/2/4: 160/80/40 kHz; 20/10/5: that span in kHz */
/* Narrow views (20, 10, 5 kHz): from the 32 kHz I/Q around the dial (dsp/sonde_iq, a ring of
 * complex int16, re then im). The newest samples end at ring index `end` (the ring's head);
 * ring_n is a power of two, at least 4096. 20 and 10 kHz: one SPEC_FFT_N FFT of the 32 kHz
 * samples (15.6 Hz bins); 5 kHz: the samples halved to 16 kHz first (a half-band low-pass),
 * 2033 points zero-padded to SPEC_FFT_N, 7.8 Hz bins.
 * The dial is column SPEC_COLS/2's lower edge, as in the other views. gain: the ring's
 * amplitude over the 160 kHz I/Q's (sonde_iq's output gain), so a carrier reads the same
 * dBFS as in spec_fft_columns. The DC reject is not needed: the tuner's LO is 12 kHz below
 * the dial, outside these views. */
void  spec_fft_columns_narrow(const int16_t *ring, uint32_t ring_n, uint32_t end, int span_khz, float gain, float *col_db);
/* the ring samples a narrow view reads (from end back): 2048, or 4095 for 5 kHz */
int   spec_fft_narrow_need(int span_khz);
/* DC reject (display only): the tuner's low-frequency noise makes a hump around the
 * LO, ~15 dB at 0 Hz, 3.5 dB at +-1 kHz (bench 2026-12-17). On: the scope learns the
 * hump (slow average, ~1.6 s at 10 frames/s) within +-SPEC_DC_BINS of the LO and
 * removes its excess over the floor at 2.6-4.4 kHz, at most SPEC_DC_MAX_DB, so the
 * floor is level. The hump is symmetric, so each offset takes the lower of the two
 * mirror bins: a signal on one side is not learned as hump and still shows. With the
 * tuner's continuous DC calibration (drivers/msi001.h) the hump is gone and a dip of
 * about +-150 Hz is left instead (-23 dB below 30 Hz, -3.5 dB at 100-300 Hz, bench
 * 2026-12-29): a bin below the floor is lifted to it, at most SPEC_DC_MAX_DB, judged from
 * its own average so a signal in the dip is not lifted. Off: raw. */
#define SPEC_DC_BINS   32                 /* +-2.5 kHz */
#define SPEC_DC_MAX_DB 20.0f
void  spec_fft_dc_reject(int on);
/* Audio scope (FT8/FT4, as WSJT-X's wide graph): SPEC_AUD_N real audio samples at
 * fs_hz (16 kHz: 256 ms, 3.9 Hz bins) -> SPEC_COLS columns from 0 to SPEC_AUD_SPAN_HZ
 * (7.9 Hz per column, about one FT8 tone spacing), dBFS, peak within a column. The samples
 * are ring[(start + i) & (ring_n - 1)]; ring_n is a power of two. One real FFT of
 * SPEC_AUD_N as a SPEC_FFT_N complex FFT (shares the panorama's buffers). */
#define SPEC_AUD_N       (2 * SPEC_FFT_N)
#define SPEC_AUD_SPAN_HZ 3000.0f
void  spec_fft_audio_columns(const float *ring, uint32_t ring_n, uint32_t start, float fs_hz, float *col_db);
#endif
