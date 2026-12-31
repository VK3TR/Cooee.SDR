/* main.c — Malahit open firmware.
 *
 * Structure:
 *   - SAI DMA IRQ (app_sai_block): IQ -> rx_chain -> audio out; decoder audio ring;
 *     spectrum snapshot; IQ statistics.
 *   - main loop: UI (ui/ui.c) edits the settings record; apply_settings() compares
 *     it with what the hardware was last set to and reprograms only what changed;
 *     settings are saved to FRAM a few seconds after the last change and on
 *     power-off (stock saves on power-off; the orange/green dot shows the state).
 *   - USB: log + console (ttyACM if00) and TS-480 CAT (if02).
 *   - Clock: RTC (LSE + backup battery) at boot, FT8 DT sync, `make settime`.
 * Hold the volume-encoder button at power-on for USB DFU (as stock).
 */
#include "hal.h"
#include "rtt.h"
#include "msi001.h"
#include "rf_agc.h"
#include "hop_meas.h"
#include "codec_nau88c22.h"
#include "frontend.h"
#include "rx_chain.h"
#include "audio_out.h"
#include "clock_trust.h"
#include "ftx_rx.h"
#include "dec_scratch.h"
#include "cw_rx.h"
#if COOEE_NN                                    /* CW-DEEP and RTTY-DEEP: not built (NN=1 retired; host-tested) */
#include "deepcw_rx.h"
#include "rttynn_rx.h"
#include "deepcw_net.h"
#include "rttynn_net.h"
#endif
#include "rtty_auto.h"
#include "navtex_rx.h"
#include "ncdxf.h"
#include "wwv_rx.h"
#include "rtc_drift.h"
#include "wefax_rx.h"
#include "wspr_rx.h"
#include "geo.h"
#include "band_plan.h"
#include "spurs.h"
#include "scan_time.h"
#include "battery.h"
#include "sonde_iq.h"
#include "rs41_rx.h"
#include "imet_rx.h"
#include "c50_rx.h"
#include "pocsag_rx.h"
#include "m17_rx.h"
#include "m17_voice.h"
#include "ism_rx.h"
#include "sstv_rx.h"
#include "aprs_rx.h"
#include "ais_rx.h"
#include "wide_iq.h"
#include "mesh_rx.h"
#include "horus_rx.h"
#include "audio_proc.h"
#if COOEE_CNR
#include "ap_cnr.h"
#endif
#include "noise_blanker.h"
#include "rds.h"
#include "ft8_timesync.h"
#include "utc_clock.h"
#include "ili9488.h"
#include "ft6x36.h"
#include "gfx.h"
#include "spectrum.h"
#include "spec_fft.h"
#include "cw_beep.h"
#include "console.h"
#include "settings.h"
#include "ui.h"
#include "sigmon.h"
#include "mirror.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <malloc.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "msg_ring.h"

#define SPLASH_MS 2000u                   /* "Cooee SDR" splash at boot and on wake */

#ifndef FW_GIT_REV
#define FW_GIT_REV "unknown"
#endif

#define IF_SHIFT_HZ 12000u            /* dial sits 12 kHz above the tuner LO (away from DC) */
#define WFM_SHIFT_HZ 0u               /* WFM needs the whole 160 kHz: station at the centre */
#define SAVE_DELAY_MS 4000u

__attribute__((section(".axisram"))) static rx_t s_rx;
__attribute__((section(".axisram"))) static aout_t s_aout;
static nb_t   s_nb;
__attribute__((section(".axisram"))) static audio_proc_t s_ap;
static ap_config_t s_ap_cfg;                  /* main loop -> ISR */
static volatile bool s_ap_pending;
static volatile float s_level_dbfs = -120.0f; /* passband level for the squelch (main loop, 4 Hz) */
__attribute__((section(".axisram"))) static cw_rx_t   s_cw;
static wwv_rx_t *s_wwv;                          /* WWV/WWVH time code (heap, 10 KB), on the 32 kHz I/Q tap */
/* the 32 kHz tap's time stamp, written by the SAI block after each block: the ring's head
 * and our clock then (a sequence lock: odd while it is written) */
static volatile uint32_t s_siq_seq, s_siq_sh;
static volatile int64_t s_siq_su;
static ncdxf_rx_t *s_ncdxf;                      /* NCDXF beacons: the dash detector (heap, 10 KB) */
static rtty_auto_t *s_rtty;                      /* classic RTTY, its tones/baud/polarity found (heap, ~36 KB) */
__attribute__((section(".axisram"))) static navtex_rx_t s_navtex;
static volatile bool s_running;

/* decoder audio ring (16 kHz float) with time stamp of the newest sample */
#define DRING 32768u
__attribute__((section(".d2_ram"))) static float s_dring[DRING];   /* 128 KB, D2-SRAM (non-cacheable, sequential use) */
static volatile uint32_t s_dw;
static volatile int64_t  s_dw_utc;
static volatile uint32_t s_dw_seq;

/* panorama snapshot: ISR copies SPEC_FFT_N IQ frames when the main loop asks */
__attribute__((section(".axisram"))) static int16_t s_snap[SPEC_FFT_N * 2];
static volatile bool s_snap_req, s_snap_ready;
/* the panorama lock: the spectrum FFT code (dsp/spec_fft.c keeps its buffers and DC state in statics),
 * the snapshot flags and the wide view's blocks. Held by the pan task while it computes, and by the
 * ui task's own users (the iqshape and hoptest benches, wide_mem, a DC relearn). Lock order: this one,
 * then s_iq_mx (the pan task's 20/10/5 kHz views read the 32 kHz tap) */
static bool rtos_up(void) { return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED; }
static SemaphoreHandle_t s_pan_mx;
__attribute__((section(".itcm_bss"))) static StaticSemaphore_t s_pan_mx_buf;   /* DTCM is full */
static void pan_lock(void) { if (s_pan_mx && rtos_up()) xSemaphoreTake(s_pan_mx, portMAX_DELAY); }
static void pan_unlock(void) { if (s_pan_mx && rtos_up()) xSemaphoreGive(s_pan_mx); }
__attribute__((section(".axisram"))) static spec_t s_spec;

/* stats */
static volatile uint32_t s_isr_cycles, s_isr_blocks;
/* HARD > HW Status: the lines on show and what they are computed from (AXI SRAM:
 * DTCM is full; NOLOAD, zeroed by main() at boot) */
typedef struct {
    ui_hw_t  hw;
    uint32_t blk, cyc, at;           /* ISR counters and time at the last fill */
    float    load;                   /* DSP (I/Q interrupt) load %, < 0 unknown */
    bool     shown, touch_ok;
    uint8_t  touch_chip;
} hwv_t;
__attribute__((section(".axisram"))) static hwv_t s_hwv;
static volatile float    s_iq_peak;
typedef struct { int32_t mn[2], mx[2]; int64_t sum[2]; uint64_t sq[2]; uint32_t n, full; } iqstat_t;
static iqstat_t s_iqs = { { 32767, 32767 }, { -32768, -32768 }, { 0, 0 }, { 0, 0 }, 0, 0 };
static volatile int32_t s_out_peak;
static volatile bool    s_tone;
/* the AR prosign on the speaker at power-off (power_off_ar); played by the SAI ISR in place of
 * the receiver audio. D3: DTCM is full, AXI is the decoders' heap. */
__attribute__((section(".d3_ram"))) static cw_beep_t s_beep;
static volatile bool s_off_mute;                 /* power-off: no receiver audio, only the AR (issue #27) */
static int16_t  s_tone_tab[160];
static uint32_t s_tone_ph;
/* HARD > Haptic, audio: a "tap" added to the output, 2.5 kHz decaying in ~3 ms (160 kHz) */
#define CLICK_N 1600
__attribute__((section(".itcm_bss"))) static int16_t s_click_tab[CLICK_N];   /* ITCM: DTCM is for the stacks */
static volatile uint32_t s_click_i = CLICK_N;    /* main sets 0 to start; the ISR counts up */
static uint32_t s_flash_until;                   /* HARD > Haptic, flash: panel inverted until then */
static volatile bool s_iq_log = true;

/* settings: what the UI edits, what the hardware has, what FRAM has */
static settings_t s_set, s_hw, s_saved;
static bool s_hw_valid, s_save_ok, s_plan_save_ok;
static bool s_plan_stored, s_spur_save_ok;      /* a band plan record is in the FRAM; the spur area is ours */
_Static_assert(BP_BLOB_MAX <= MIRROR_PLAN_MAX && SET_MEM_BLOB_LEN <= MIRROR_PLAN_MAX, "the browser page's blobs must fit a mirror frame");
static uint32_t s_changed_at;
static ui_status_t s_st = { .smeter_dbm = -127.0f };   /* the floor until measured (a wide view at boot holds it) */
static uint32_t s_real_lo;
/* overload protection (ours, not stock): IF gain backs off while the codec clips */
static int s_backoff_db;
static volatile uint32_t s_clip_count;
static volatile float s_pk250;
/* RF GAIN one step past 59 is "AGC": dsp/rf_agc.c sets the IF gain from the I/Q peak */
#define RF_GAIN_AGC 60
__attribute__((section(".axisram"))) static rf_agc_t s_rfagc;   /* NOLOAD: rf_agc_init() at boot */
static bool rf_agc_on(void) { return s_set.rf_gain >= RF_GAIN_AGC; }
static int eff_gain(void)
{
    if (rf_agc_on()) return s_rfagc.gain;
    int g = (int)s_set.rf_gain - s_backoff_db; return g < 0 ? 0 : g;
}
static char s_boot_fram[120], s_boot_clock[80];
static char s_boot_touch[112];            /* the touch-controller boot line, for status */
static bool s_clock_set;               /* UTC came from the RTC, HARD > Set Clock or `make settime` */
static bool s_clock_doubt;             /* from the RTC after a loss of supply: may be off until synced (clock_trust.h) */
static uint32_t s_rtc_synced_at;       /* board_millis() of the last FT8 write-back check, 0 = never */

void app_tick_1khz(void) { utc_tick_1khz(); }

/* SONDE decoder: its own 32 kHz complex tap of the 160 kHz I/Q (RS41 is 4800 Bd GFSK,
 * too wide for the 16 kHz audio the other decoders use) */
static sonde_iq_t s_siq;
static pocsag_rx_t *s_pocsag;
static m17_rx_t *s_m17;
/* M17 voice: the audio interrupt reads it, the decode task decodes into it (m17_voice.h). Cleared
 * with interrupts off before it is freed (m17_voice_stop) */
static m17_voice_t *volatile s_m17v;
static ism_rx_t *s_ism;                      /* ISM 433.92 MHz OOK (heap while selected) */
static sstv_rx_t *s_sstv;
static wefax_rx_t *s_wefax;                  /* WEFAX (heap while selected; draws into s_sstv_img) */
static aprs_rx_t *s_aprs;
static uint16_t *s_sstv_img;                 /* UI_SSTV_W x UI_SSTV_H RGB565, heap */
static int s_sstv_w = UI_SSTV_W, s_sstv_h = UI_SSTV_H;
static sonde_iq_sample_t *s_siq_ring;
static sonde_iq_t s_siq2;                    /* AIS channel B (s_siq = channel A) */
static sonde_iq_sample_t *s_siq2_ring;
static ais_rx_t *s_ais[2];
static wide_iq_t s_wiq;                      /* MESH: full-rate 160 kHz I/Q tap */
static wide_iq_sample_t *s_wiq_ring;
static mesh_rx_t *s_mesh;
#define WIQ_RING WIDE_IQ_RING_DEFAULT
#define AIS_SPLIT_HZ 25000                   /* dial 162.000: A 161.975, B 162.025 */
#define AIS_NAMES 48
typedef struct { uint32_t mmsi; char name[35]; } ais_name_t;   /* as ais_msg_t.name */
static ais_name_t *s_ais_names;               /* heap, with the decoder */
static unsigned s_ais_next;

static rs41_rx_t *s_rs41;
static imet_rx_t *s_imet;                    /* SONDE, type iMet-4 */
static c50_rx_t *s_c50;                      /* SONDE, type SRS-C50 */
#define SIQ_RING 8192u
static horus_rx_t *s_horus;          /* HORUS decoder (USB audio, heap while selected) */

__attribute__((section(".axisram"))) static hop_meas_t s_hop;   /* console "hoptest" (3 KB) */

/* Wide spectrum (ZOOM_WIDE 480 kHz / ZOOM_WIDE2 960 kHz, dsp/spec_fft.h): one sweep = 4 or 8
 * consecutive blocks, each at its segment's LO. The ISR does the tuning at block boundaries, so each block holds only ~0.7 ms of
 * settling at its start, where the panorama's window is near zero (console hoptest): at the boundary
 * it tunes segment 0; at each next one it keeps the finished block and tunes the next segment, and
 * after the last, home. The main loop starts a sweep (WS_START), draws it when WS_DONE, and cancels
 * it (wide_cancel) before any tuner write of its own. Blocks: s_snap (not requested meanwhile) + up to
 * 7 more, 56 KB from the heap while a wide view is shown (wide_mem): decoders are paused then. */
enum { WS_IDLE, WS_START, WS_CAP, WS_DONE };
static volatile int s_wsw_stage, s_wsw_k, s_wsw_n;
static uint32_t s_wsw_lo[SPEC_WIDE_SEGS_MAX], s_wsw_home;
static int32_t s_wsw_off[SPEC_WIDE_SEGS_MAX];          /* each segment's LO - home: as planned, or raised (tuner_seg_lo_hz) */
static msi001_gain_t s_wsw_g;
static int16_t *s_wseg[SPEC_WIDE_SEGS_MAX] = { s_snap };
static void *s_wmem;
static volatile bool s_wide_mute;              /* audio off while the wide view is shown, or a scan sweeps */

/* MONITOR > SCAN (ui/ui.c): the wide view's sweep with a longer plan. Steps of SPEC_WIDE_STEP_HZ
 * (120 kHz), each one I/Q block at its own LO, of which only +-60 kHz is used (the codec's
 * anti-alias filter, dsp/spec_fft.h). The ISR takes up to SPEC_WIDE_SEGS_MAX steps in one go (a
 * batch, ~0.1 s), the pan task turns each into x1 columns (421 Hz) with all but its own 120 kHz
 * blank, and the ui task gives them to the signal monitor, then starts the next batch. A batch
 * keeps one front-end setting (band filter, LF preselector, LNA GR, antenna relay), set from the
 * ui task before it starts. Every other sweep is shifted half a step: the LO's dead zone in one
 * plan (+-1 kHz, ui/sigmon.h) is the middle of a step in the other. Audio is muted while it
 * sweeps; the decoders are off (the monitor is on); the spectrum stands still. */
static struct {
    uint8_t  st;                 /* UI_SCAN_OFF / RUN / LISTEN, as applied */
    uint8_t  plan;               /* 0: steps centred on from + 60 kHz + k 120 kHz; 1: on from + k 120 kHz */
    uint16_t next, n;            /* the batch: its first step, how many */
    uint32_t from, to;           /* Hz */
    uint32_t lo[SPEC_WIDE_SEGS_MAX];   /* each step's LO as the tuner made it (F correct taken off) */
    float    gain_db;            /* the batch's front-end gain (as front_gain_db) */
    scan_time_t tm;                                     /* the sweep time (scan_time.h) */
    float   *cols;               /* SPEC_WIDE_SEGS_MAX x SPEC_COLS from the heap while a scan is on, */
    int8_t  *pos;                /* then each column's peak bin (spec_fft_peak_pos), in the same block */
} s_scan;
static bool s_mon_rows;          /* the monitor holds its rows (8 KB of heap): the decoders are off */

static void wide_cancel(void)
{
    __disable_irq();
    if (s_wsw_stage == WS_START || s_wsw_stage == WS_CAP) s_wsw_stage = WS_IDLE;   /* the caller tunes */
    __enable_irq();
}

void app_sai_block(const int16_t *iq, int16_t *out, uint32_t frames)
{
    uint32_t c0 = DWT->CYCCNT;
    if (s_wsw_stage == WS_START) {
        s_wsw_k = 0; msi001_tune(s_wsw_lo[0], &s_wsw_g); s_wsw_stage = WS_CAP;
    } else if (s_wsw_stage == WS_CAP) {
        int k = s_wsw_k;
        memcpy(s_wseg[k], iq, sizeof s_snap);
        if (++k < s_wsw_n) { msi001_tune(s_wsw_lo[k], &s_wsw_g); s_wsw_k = k; }
        else { msi001_tune(s_wsw_home, &s_wsw_g); s_wsw_stage = WS_DONE; }
    }
    if (s_hop.armed) hop_meas_block(&s_hop, iq, frames, c0);   /* before the blanker edits the block */
    float audio[SAI_FRAMES / RX_DECIM + 4], right[SAI_FRAMES / RX_DECIM + 4];
    if (s_ap_pending) { audio_proc_config(&s_ap, &s_ap_cfg); s_ap_pending = false; }
    nb_process_iq16(&s_nb, (int16_t *)iq, frames);   /* in place on our own DMA buffer (half not in use by DMA) */
    /* WFM stereo: L in audio[], R in right[] (both = mono until the pilot locks) */
    const bool stereo = s_rx.m.mode == RX_MODE_WFM && s_rx.stereo_on;
    size_t n = rx_process_stereo(&s_rx, iq, frames, audio, stereo ? right : NULL, sizeof audio / sizeof audio[0]);
    float mono[SAI_FRAMES / RX_DECIM + 4];
    if (stereo) for (size_t i = 0; i < n; ++i) mono[i] = 0.5f * (audio[i] + right[i]);
    float *dec_in = stereo ? mono : audio;            /* decoders and USB audio get mono */
    sonde_iq_process(&s_siq, iq, frames);            /* return at once unless a 32 kHz I/Q decoder is on */
    if (s_wwv) {                                     /* WWV: when the newest sample came in, on our clock */
        s_siq_seq++;
        s_siq_sh = atomic_load_explicit(&s_siq.head, memory_order_relaxed);
        s_siq_su = utc_now_ms();
        s_siq_seq++;
    }
    sonde_iq_process(&s_siq2, iq, frames);
    wide_iq_process(&s_wiq, iq, frames);

    int16_t pk = 0;
    for (uint32_t i = 0; i < frames * 2; i += 16) { int16_t v = iq[i] < 0 ? -iq[i] : iq[i]; if (v > pk) pk = v; }
    if (pk / 32768.0f > s_iq_peak) s_iq_peak = pk / 32768.0f;
    if (pk / 32768.0f > s_pk250) s_pk250 = pk / 32768.0f;
    for (uint32_t i = 0; i < frames; ++i) {
        const int32_t v[2] = { iq[2 * i + 1], iq[2 * i] };     /* I (R), Q (L) */
        for (int c = 0; c < 2; ++c) {
            if (v[c] < s_iqs.mn[c]) s_iqs.mn[c] = v[c];
            if (v[c] > s_iqs.mx[c]) s_iqs.mx[c] = v[c];
            s_iqs.sum[c] += v[c];
            s_iqs.sq[c]  += (uint64_t)(v[c] * v[c]);
            if (v[c] >= 32767 || v[c] <= -32767) { s_iqs.full++; s_clip_count++; }
        }
    }
    s_iqs.n += frames;

    uint32_t w = s_dw;
    for (size_t i = 0; i < n; ++i) s_dring[(w + i) % DRING] = dec_in[i];
    s_dw_seq++;
    s_dw = w + (uint32_t)n;
    s_dw_utc = utc_now_ms();
    s_dw_seq++;

    if (s_snap_req && !s_snap_ready) {
        memcpy(s_snap, iq, sizeof s_snap);
        s_snap_req = false; s_snap_ready = true;
    }

    if (stereo) {
        audio_proc_run_stereo(&s_ap, audio, right, n, s_level_dbfs);
        for (size_t i = 0; i < n; ++i) mono[i] = 0.5f * (audio[i] + right[i]);
        usb_audio_push(iq, frames, mono, (uint32_t)n);
        aout_push_stereo(&s_aout, audio, right, n);
    } else {
        audio_proc_run(&s_ap, audio, n, s_level_dbfs);   /* NR, AGC, EQ, squelch */
        m17_voice_t *const mv = s_m17v;
        if (mv) (void)m17_voice_read(mv, audio, n);  /* an M17 transmission: its voice, or silence */
        usb_audio_push(iq, frames, audio, (uint32_t)n);
        aout_push(&s_aout, audio, n);
    }
    aout_render(&s_aout, out, frames);
    if (s_tone)
        for (uint32_t i = 0; i < frames; ++i) {
            out[2 * i] = out[2 * i + 1] = s_tone_tab[s_tone_ph];
            if (++s_tone_ph == 160) s_tone_ph = 0;
        }
    for (uint32_t i = 0, k = s_click_i; i < frames && k < CLICK_N; ++i, ++k) {
        for (int c = 0; c < 2; ++c) {
            int32_t v = out[2 * i + c] + s_click_tab[k];
            out[2 * i + c] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        s_click_i = k + 1;
    }
    if (s_wide_mute || s_off_mute) memset(out, 0, frames * 2 * sizeof out[0]);
    if (s_beep.active) cw_beep_render(&s_beep, out, frames);   /* after the wide view's mute: it plays there too */
    int32_t op = s_out_peak;
    for (uint32_t i = 0; i < frames * 2; i += 4) { int32_t v = out[i] < 0 ? -out[i] : out[i]; if (v > op) op = v; }
    s_out_peak = op;

    s_isr_cycles += DWT->CYCCNT - c0;
    s_isr_blocks++;
}

/* ------------------------------------------------------------------ radio */
static rx_mode_t rx_mode_for(int dm)
{
    switch (dm) {
    case DM_LSB: return RX_MODE_LSB;
    case DM_USB: return RX_MODE_USB;
    case DM_CW:  return RX_MODE_CW;
    case DM_NFM: return RX_MODE_NFM;
    case DM_WFM: return RX_MODE_WFM;
    case DM_SAM: return s_set.sam_sb == 1 ? RX_MODE_SAMU : s_set.sam_sb == 2 ? RX_MODE_SAML : RX_MODE_SAM;
    default:     return RX_MODE_AM;
    }
}

static void set_demod(int dm, int lo, int hi)
{
    static rx_modecfg_t staging;            /* filter design outside the ISR */
    const rx_mode_t rm = rx_mode_for(dm);
    /* SAM-U / SAM-L: the SAM edges (default 0..4500) as one sideband, its low edge at 100 Hz
     * or more so the carrier stays out (a one-sided filter from 0 Hz would pass it, doubled) */
    if ((rm == RX_MODE_SAMU || rm == RX_MODE_SAML) && lo < 100) lo = 100;
    rx_design_mode(&staging, rm, (float)lo, (float)hi);
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);
    rx_apply_mode(&s_rx, &staging);
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
}

static void rx_locked(void (*f)(rx_t *, int), int v) { NVIC_DisableIRQ(DMA2_Stream5_IRQn); f(&s_rx, v); NVIC_EnableIRQ(DMA2_Stream5_IRQn); }

/* AUDIO menu -> audio_proc + noise blanker. Value ranges are ours (stock ranges unrecovered). */
/* Stock's S-meter correction for "LNA/MIX1 GR" depends on the band (0x08008668..0x0800871e):
 * -24 dB below 250 MHz, -7 dB 250 MHz-1 GHz, -4.5 dB 1-2 GHz. "MIX/MIX2 GR" is -19 dB at
 * every frequency (0x080086f4). The preamp +15 dB is ours (unverified). */
static float lna_gr_db(uint32_t hz) { return hz < 250000000u ? 24.0f : hz < 1000000000u ? 7.0f : 4.5f; }
/* LNA/MIX1 GR in effect at hz. Auto: on 1.8-4.5 MHz (160 and 80 m), where the optional HF
 * board's 1.5-4.5 MHz band-pass would keep medium wave out; without it, strong MW stations
 * mix in the tuner into false AM "stations" on 80 m, and GR removes them (bench 2026-12-16). */
static bool lna_on(const settings_t *s, uint32_t hz)
{
    return s->lna_gr == 1 || (s->lna_gr == 2 && hz >= 1800000u && hz < 4500000u);
}

#define SPEC_BOTTOM_DBM (-130.0f)          /* panorama scale bottom (spec_to_dbm()) */
/* dBm = passband dBFS - front_gain_db() - SMETER_CAL_DB, for the S-meter, the panorama and the
 * squelch threshold. Calibrated 2026-12-25 with a tinySA (low output, sine) through 20-50 dB of
 * fixed pads into the antenna socket, USB, 1 kHz tone, IF gain 30 (backed off to 18 and 0 at the
 * top): 20 m S1..S9+40 all within 13.0-14.1 dB of the old constant 45 (S1 and S3 corrected for
 * the noise floor), S9 on 80 / 40 / 20 m 13.0 dB, on 10 m 15.0 dB. Was 45 (noise floor set by eye). */
#define SMETER_CAL_DB   32.0f

/* front-end gain in use, dB, for the S-meter, the squelch threshold and the panorama */
static float front_gain_at(uint32_t hz)   /* as tuned to hz (a scan's step) */
{
    return (float)eff_gain() - (lna_on(&s_set, hz) ? lna_gr_db(hz) : 0.0f) - (s_set.mix_gr ? 19.0f : 0.0f)
           + (s_set.preamp ? 15.0f : 0.0f) - (s_set.pga_boost_off ? (float)CODEC_PGA_BOOST_DB : 0.0f);
}
static float front_gain_db(void) { return front_gain_at(s_set.freq_hz); }

/* Neural NR memory (ap_hn_t, 27 KB): heap, only while NR N is on. Kept in AXI SRAM it left FT8
 * (328 KB in one block) no room to start. Attached and detached with the audio interrupt masked:
 * that interrupt is the only user. */
static ap_hn_t *s_hn;

static void hn_release(void)
{
    if (!s_hn) return;
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);
    audio_proc_attach_hn(&s_ap, NULL);
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    free(s_hn); s_hn = NULL;
}

static bool hn_acquire(void)
{
    if (s_hn) return true;
    ap_hn_t *h = malloc(sizeof *h);
    if (!h || ap_hn_init(h) != 0) { free(h); return false; }
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);
    audio_proc_attach_hn(&s_ap, h);
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    s_hn = h;
    return true;
}

/* NR N cannot get its memory (a big decoder holds the heap): NR off, and say so. Off rather than
 * the spectral NR, so the rail box's cycle (off, NR, NR N) still comes back round to off. */
static void hn_give_up(const char *why)
{
    hn_release();
    if (s_set.nr_type != NR_TYPE_NEURAL) return;
    s_set.nr_type = NR_TYPE_SPECTRAL; s_set.nr_on = 0;
    ui_decode_line("NR N: no room next to this decoder (NR off)");
    rtt_printf("NR N: %s; NR off\n", why);
}

static void apply_audio(void)
{
    ap_config_t c;
    ap_config_default(&c);
    if (s_set.nr_on && s_set.nr_type == NR_TYPE_NEURAL) { if (!hn_acquire()) hn_give_up("no heap for its 27 KB"); }
    else hn_release();
    c.nr_on = s_set.nr_on; c.nr_thresh = s_set.nr_thresh; c.nr_neural = s_set.nr_type == NR_TYPE_NEURAL;
    c.anf_mode = (s_set.mode == DM_WFM || s_set.mode == DM_CW) ? 0 : s_set.anf_mode;   /* it would eat the CW note / the music */
    c.bw_hz = (float)(s_set.bw_hi[s_set.mode] - (s_set.mode == DM_USB || s_set.mode == DM_LSB || s_set.mode == DM_CW ? s_set.bw_lo[s_set.mode] : 0));
    c.agc_mode = (ap_agc_mode_t)s_set.agc_mode;
    c.agc_lim_db = 20.0f * log10f(s_set.agc_lim / 100.0f);
    c.agc_gain_db = s_set.agc_gain;
    c.manual_gain_db = s_set.man_gain;
    c.voice_comp = s_set.mode == DM_NFM ? s_set.voice_comp : 0;      /* walkie-talkie voices: NFM only */
    c.eq = s_set.mode == DM_WFM ? (ap_eq_preset_t)s_set.eq_type : AP_EQ_OFF;
    c.sql_on = s_set.sql_on;
    /* SQL threshold 0..100 on the S-meter scale (-127..-33 dBm) -> passband dBFS */
    float thr_dbm = -127.0f + s_set.sql_thresh * 0.94f;
    float g = front_gain_db();
    c.sql_thresh_db = thr_dbm + g + SMETER_CAL_DB;
    c.sql_hyst_db = 3.0f;
    c.asq_on = s_set.asql_on;
    c.asq_kind = s_set.mode == DM_NFM ? AP_ASQ_FM_NOISE : AP_ASQ_SNR;
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);               /* the SAI block reads s_ap_cfg */
    s_ap_cfg = c;
    s_ap_pending = true;
    nb_set(&s_nb, s_set.nb_on, (float)s_set.nb_thresh, s_set.nb_config + 1);
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
}

/* the decoder that runs: none while the wide spectrum is shown (its gaps) or the signal monitor is
 * on (its rows are on the heap, and VK3TR wants the decoders off then); the choice is kept */
static int dec_run(void) { return zoom_wide(s_set.zoom) || s_mon_rows ? DEC_OFF : s_set.decoder; }
static bool audio_scope(void);
/* a 20/10/5 kHz view of the RF (not the audio scope) */
static bool narrow_view(void) { return zoom_narrow(s_set.zoom) && !audio_scope(); }
/* MESH: LO on the channel centre (LoRa is wider than the I/Q; keep it symmetric) */
static uint32_t if_shift(void) { return s_set.mode == DM_WFM || dec_run() == DEC_MESH ? WFM_SHIFT_HZ : IF_SHIFT_HZ; }

/* where the taps' channels sit in the I/Q (dial, or AIS A/B either side of it) */
static void siq_set_shifts(void)
{
    float base = (float)((int64_t)s_set.freq_hz - (int64_t)s_real_lo);
    float split = dec_run() == DEC_AIS ? (float)AIS_SPLIT_HZ : 0.0f;
    sonde_iq_set_shift(&s_siq, base - split);
    sonde_iq_set_shift(&s_siq2, base + split);
    sonde_iq_set_iq(&s_siq, s_rx.iq_swap, s_rx.q_invert);
    sonde_iq_set_iq(&s_siq2, s_rx.iq_swap, s_rx.q_invert);
    wide_iq_set_shift(&s_wiq, base);                   /* channel centre to 0 Hz */
    wide_iq_set_iq(&s_wiq, s_rx.iq_swap, s_rx.q_invert);
    /* the blanker fills its gaps with the dial at 0 Hz; it sees the raw slots, so one of the
     * swap and the invert mirrors the dial to the other side (both: back again) */
    nb_set_shift(&s_nb, (s_rx.iq_swap != 0) != (s_rx.q_invert != 0) ? -base : base);
}

static float s_spec_off_hz;                     /* spectrum centre - LO (set by retune) */
/* FT8/FT4/WSPR: the scope and waterfall show the receiver's audio, 0-3 kHz (WSJT-X wide
 * graph); a long press there shows the spot map instead (ui.c) */
static bool audio_scope(void)
{
    bool dflt = dec_run() == DEC_FT8 || dec_run() == DEC_FT4 || dec_run() == DEC_WSPR;
    return dflt != (s_set.scope_flip != 0);                /* the AUDIO / RF button swaps them */
}

/* IF gain only (RF AGC): same LO, so msi001_tune() writes just reg1; decoders and the
 * channel shift are left alone. The squelch threshold follows the gain (apply_audio). */
static void apply_audio(void);
static void apply_if_gain(void)
{
    if (s_scan.st == UI_SCAN_RUN) { apply_audio(); return; }   /* the next batch takes the gain */
    wide_cancel();
    uint32_t lo = tuner_lo_hz(s_set.freq_hz, if_shift());
    int64_t corr = (int64_t)lo * s_set.fcorr_hz / 100000000LL;
    msi001_gain_t g = { .if_gain_db = (uint8_t)eff_gain(), .lna_reduce = lna_on(&s_set, s_set.freq_hz), .mixer_reduce = s_set.mix_gr };
    msi001_tune((uint32_t)((int64_t)lo + corr), &g);
    apply_audio();
}

/* RTTY on the audio scope: dashed guides on the mark and space tones the decoder uses (found or fixed),
 * so the signal can be tuned onto them. None while it searches, in RF view, or with another decoder. */
static void iq_lock(void);
static void iq_unlock(void);
static void rtty_guides(void)
{
    int g[2] = { -1, -1 };
    if (s_st.audio_scope && s_set.decoder == DEC_RTTY && s_rtty) {
        rtty_auto_status_t st;
        iq_lock(); rtty_auto_get_status(s_rtty, &st); iq_unlock();   /* the stream task runs it */
        if (st.locked && st.shift_hz > 0) {
            const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS, lo = st.centre_hz - 0.5f * st.shift_hz, hi = st.centre_hz + 0.5f * st.shift_hz;
            const float f[2] = { st.reversed ? hi : lo, st.reversed ? lo : hi };   /* mark, space */
            for (int k = 0; k < 2; ++k) { int x = (int)lroundf(f[k] / ahpc); g[k] = x >= 0 && x < SPEC_COLS ? x : -1; }
        }
    }
    s_spec.guide_x[0] = g[0]; s_spec.guide_x[1] = g[1];
}

/* the panorama scale. The narrow views' finer bins hold less noise (15.6 Hz at 20 / 10 kHz and
 * 7.8 Hz at 5 kHz, against 78 Hz): the bottom goes down by as much (7 and 10 dB), so the noise
 * floor stays where it is at 40 kHz and a carrier still reads its true dBm */
static void spec_scale(void)
{
    if (!s_set.wtf_auto_off && s_spec.au_valid) return;   /* spec_push() keeps the scale */
    float bottom = SPEC_BOTTOM_DBM;
    if (narrow_view()) bottom -= s_set.zoom == ZOOM_N5 ? 10.0f : 7.0f;
    s_spec.range_db = s_set.fft_scale; s_spec.ref_db = bottom + s_set.fft_scale;
}

static void retune(void)
{
    wide_cancel();
    uint32_t dial = s_set.freq_hz;
    uint32_t lo = tuner_lo_hz(dial, if_shift());
    {   /* RF AGC: a jump beyond the I/Q span leaves the signals it remembered */
        static uint32_t agc_lo;
        if ((lo > agc_lo ? lo - agc_lo : agc_lo - lo) > 80000u) rf_agc_retune(&s_rfagc);
        agc_lo = lo;
    }
    /* F correct: Hz of error at 100 MHz, scaled with frequency (a reference-oscillator error) */
    int64_t corr = (int64_t)lo * s_set.fcorr_hz / 100000000LL;
    msi001_gain_t g = { .if_gain_db = (uint8_t)eff_gain(), .lna_reduce = lna_on(&s_set, dial), .mixer_reduce = s_set.mix_gr };
    uint32_t real = msi001_tune((uint32_t)((int64_t)lo + corr), &g);
    real = (uint32_t)((int64_t)real - corr);
    fe_set_frequency(dial);
    rx_set_shift(&s_rx, (float)((int64_t)dial - real));
    rx_locked(rx_rds_tuned, (int)dial);              /* another station: its PI/PS/RT, not the last one's (PR #33) */
    s_real_lo = real;
    siq_set_shifts();
    iq_lock();                                       /* the stream task runs these decoders */
    if (s_rs41) rs41_rx_reset(s_rs41);
    if (s_imet) imet_rx_reset(s_imet);
    if (s_c50) c50_rx_reset(s_c50);
    if (s_pocsag) pocsag_rx_reset(s_pocsag);
    if (s_m17) m17_rx_reset(s_m17);
    if (s_ism) ism_rx_reset(s_ism);
    for (int i = 0; i < 2; ++i) if (s_ais[i]) ais_rx_reset(s_ais[i]);
    if (s_mesh) lora_rx_reset(mesh_rx_phy(s_mesh));
    if (s_sstv) sstv_rx_reset(s_sstv);
    if (s_aprs) aprs_rx_reset(s_aprs);
    if (s_horus) horus_rx_reset(s_horus);
    iq_unlock();
    float hpc = zoom_wide(s_set.zoom) ? (float)(zoom_wide_segs(s_set.zoom) * SPEC_WIDE_STEP_HZ) / SPEC_COLS : spec_fft_hz_per_col(s_set.zoom);
    /* Spectrum centre: at 1x the whole +-80 kHz I/Q band around the LO fills the screen and
     * the dial marker sits right of centre by the IF shift; at 2x/4x it is centred on the dial. */
    uint32_t centre = s_set.zoom == 2 || s_set.zoom == 4 || zoom_narrow(s_set.zoom) ? dial : real;
    s_spec_off_hz = (float)((int64_t)centre - (int64_t)real);
    s_spec.marker_x = SPEC_COLS / 2 + (int)lroundf((float)((int64_t)dial - (int64_t)centre) / hpc);
    /* passband shading: the band the demodulator takes, as the DSP clamps it (issue #28: WFM
     * shaded +-its FILTER setting, which the discriminator ignores; it takes the whole window) */
    const rx_mode_t rm = rx_mode_for(s_set.mode);
    int lo_e = s_set.bw_lo[s_set.mode];
    if ((rm == RX_MODE_SAMU || rm == RX_MODE_SAML) && lo_e < 100) lo_e = 100;   /* as set_demod */
    float a, b, af0, af1;
    rx_band(rm, (float)lo_e, (float)s_set.bw_hi[s_set.mode], &a, &b, &af0, &af1);
    s_spec.band_x0 = s_spec.marker_x < 0 ? -1 : s_spec.marker_x + (int)lroundf(a / hpc);
    s_spec.band_x1 = s_spec.marker_x < 0 ? -1 : s_spec.marker_x + (int)lroundf(b / hpc);
    s_st.centre_hz = centre; s_st.hz_per_col = hpc;
    s_st.audio_scope = audio_scope();
    spec_scale();
    s_wide_mute = (zoom_wide(s_set.zoom) && !s_st.audio_scope) || s_scan.st == UI_SCAN_RUN;
    if (s_st.audio_scope) {                          /* audio: 0 Hz at column 0, the passband shaded, no marker */
        const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS, f0 = af0, f1 = af1;
        s_spec.marker_x = -1;
        s_spec.band_x0 = (int)lroundf(f0 / ahpc);
        s_spec.band_x1 = (int)lroundf(f1 / ahpc);
        if (s_spec.band_x1 >= SPEC_COLS) s_spec.band_x1 = SPEC_COLS - 1;
        s_st.centre_hz = (uint32_t)(SPEC_AUD_SPAN_HZ / 2); s_st.hz_per_col = ahpc;
    }
    rtty_guides();
}

/* ---- the stream task: the I/Q decoders (FreeRTOS port phase 4) ----
 * RS41, iMet, C50, POCSAG, M17, ISM, AIS, WWV and MESH demodulate from the 32 kHz and 160 kHz I/Q
 * rings (256 ms and 102 ms deep). The stream task, above the main loop, drains them every 4 ms, so a
 * slow pass of the main loop (a redraw, the mirror waiting for USB, a long console reply) no longer
 * makes them lose samples. The decoders on the 2 s audio ring stay in the main loop.
 * - s_iq_mx (recursive): the stream task holds it while it drains; the main loop takes it wherever it
 *   makes, frees, resets or retunes those decoders or their rings (start_decoder, retune, siq_open,
 *   siq_stop, the WWV clock step, the 5 s stats).
 * - Their callbacks run in the stream task. They copy the result into s_dfr (heap, only while such a
 *   decoder runs; single producer, single consumer) and the main loop runs the on_* handler on the
 *   copy (dfr_drain): the screen, the map, the clock and the log stay the main loop's. */
#define STREAM_POLL_MS 4u
static StaticSemaphore_t s_iq_mx_buf;
static SemaphoreHandle_t s_iq_mx;
static TaskHandle_t s_strm;
static volatile bool s_strm_hang;     /* hangtest 3 */
/* the decoder the stream task feeds from the audio ring: set by start_decoder under s_iq_mx. Not
 * dec_run(): s_set changes as soon as the user picks, before the old decoder has stopped */
static int s_strm_dec = DEC_OFF;
static void iq_lock(void) { if (s_iq_mx && rtos_up()) xSemaphoreTakeRecursive(s_iq_mx, portMAX_DELAY); }
static void iq_unlock(void) { if (s_iq_mx && rtos_up()) xSemaphoreGiveRecursive(s_iq_mx); }
static bool in_stream(void) { return s_strm && rtos_up() && xTaskGetCurrentTaskHandle() == s_strm; }

/* the results (app/msg_ring.c): 3 mesh packets (1.15 KB each) or 7 AIS messages */
#define DFR_BYTES 4096u
static msg_ring_t s_dfr;
typedef msg_ring_fn dfr_fn_t;
static void dfr_put(dfr_fn_t fn, const void *a, uint32_t na, const void *b, uint32_t nb) { msg_ring_put(&s_dfr, fn, a, na, b, nb); }
static void dfr_drain(void) { msg_ring_drain(&s_dfr); }

/* start_decoder, under s_iq_mx: the old decoder's last results shown, the buffer freed; a new one
 * when an I/Q decoder runs (freed before the next decoder takes the heap: FT8 needs ~328 KB in one piece) */
static void dfr_free(void) { dfr_drain(); free(s_dfr.buf); msg_ring_init(&s_dfr, NULL, 0); }
static void dfr_alloc(void)
{
    if (s_dfr.buf) return;
    void *b = malloc(DFR_BYTES);
    if (!b) rtt_printf("decoder: no heap for its %u-byte results buffer\n", DFR_BYTES);
    msg_ring_init(&s_dfr, b, DFR_BYTES);
}

/* the callbacks the I/Q decoders get: in the stream task, a copy for the main loop; anywhere else
 * (a reset in retune, before the scheduler) the handler at once, as before */
#define DFR_STRUCT(name, type) \
    static void dfh_##name(void *p, uint32_t n) { (void)n; on_##name((const type *)p, NULL); } \
    static void dfr_##name(const type *v, void *u) \
    { if (in_stream()) dfr_put(dfh_##name, v, sizeof *v, NULL, 0); else on_##name(v, u); }

static void on_text(const char *t, void *u) { (void)u; ui_decode_text(t); rtt_printf("%s", t); }
/* CW, RTTY and NAVTEX text */
static void dfh_text(void *p, uint32_t n) { (void)n; on_text(p, NULL); }
static void dfr_text(const char *t, void *u)
{
    if (in_stream()) dfr_put(dfh_text, t, (uint32_t)strlen(t) + 1u, NULL, 0); else on_text(t, u);
}

/* For the SSTV and WEFAX callbacks, which keep the picture themselves (in the stream task: a row the
 * screen draws while it fills shows torn for one frame at most) and tell the UI: the rows changed, a
 * status line, a log line. From the stream task these go to the main loop in order; else at once. */
typedef struct { int a, b; } dfr_rows_t;
static void dfh_rows(void *p, uint32_t n) { (void)n; const dfr_rows_t *r = p; ui_sstv_rows(r->a, r->b); }
static void ui_rows_d(int a, int b)
{
    if (in_stream()) { dfr_rows_t r = { a, b }; dfr_put(dfh_rows, &r, sizeof r, NULL, 0); } else ui_sstv_rows(a, b);
}
static void dfh_stext(void *p, uint32_t n) { (void)n; const int *i = p; ui_sstv_text(*i, (const char *)(i + 1)); }
static void ui_text_d(int line, const char *t)
{
    if (in_stream()) dfr_put(dfh_stext, &line, sizeof line, t, (uint32_t)strlen(t) + 1u); else ui_sstv_text(line, t);
}
static void dfh_log(void *p, uint32_t n) { (void)n; rtt_printf("%s", (const char *)p); }
static void log_d(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_d(const char *fmt, ...)
{
    char b[160];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (in_stream()) dfr_put(dfh_log, b, (uint32_t)strlen(b) + 1u, NULL, 0); else rtt_printf("%s", b);
}

static void on_wspr(const wspr_decode_t *d, void *u)
{
    (void)u;
    int64_t t = d->slot_start_ms / 1000;
    char line[80];
    snprintf(line, sizeof line, "%02d%02d %+3d %+4.1f %4.0f %+d %s", (int)((t / 3600) % 24), (int)((t / 60) % 60),
             (int)lroundf(d->snr_db), d->dt_s, d->freq_hz, (int)lroundf(d->drift_hz), d->text);
    rtt_printf("wspr: %s\n", line);
    ui_decode_line(line);
    ui_wspr_spot(d->text, d->snr_db, d->slot_start_ms);
}

/* NCDXF: the beacon band under the dial (CW or USB, the beacon in the passband), else -1 */
static int ncdxf_band_now(void)
{
    const int m = s_set.mode;
    if (m != DM_CW && m != DM_USB) return -1;
    return ncdxf_band(s_set.freq_hz, s_set.bw_lo[m], s_set.bw_hi[m]);
}

/* One slot heard: a line ("12:03:50 14.100 VK6RBP Australia    1W +22 dB  2650 km 285"),
 * and the beacon on the map when heard. The level is the weakest dash heard. */
static void on_ncdxf(int band, int beacon, int dashes, float snr_db, void *u)
{
    (void)u;
    const ncdxf_beacon_t *b = &ncdxf_beacons[beacon];
    static const char *const DASH_W[5] = { "--", "100W", "10W", "1W", "0.1W" };
    int64_t t = utc_now_ms() - 1000;                     /* reported when the next slot has begun */
    t -= t % NCDXF_SLOT_MS;
    const int tod = (int)((t / 1000) % 86400);
    char where[24] = "", line[80];
    double hl, ho, bl, bo;
    if (s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho) && geo_locator_to_latlon(b->grid, &bl, &bo)) {
        geo_look_t g = geo_look(hl, ho, 0.0, bl, bo, 0.0);
        snprintf(where, sizeof where, " %5.0f km %03.0f", g.dist_km, g.bearing_deg);
    }
    char lvl[12] = "";
    if (dashes > 0) snprintf(lvl, sizeof lvl, " %+3.0f dB", (double)snr_db);
    snprintf(line, sizeof line, "%02d:%02d:%02d %6.3f %-6s %-12.12s %4s%s%s", tod / 3600, tod / 60 % 60, tod % 60,
             ncdxf_hz[band] / 1e6, b->call, b->where, DASH_W[dashes], lvl, dashes > 0 ? where : "");
    rtt_printf("NCDXF %s %s %d dash%s%s\n", b->call, b->grid, dashes, dashes == 1 ? "" : "es", lvl);
    if (dashes > 0) {                                    /* the screen lists only the beacons heard */
        ui_decode_line(line);
        char spot[32];
        snprintf(spot, sizeof spot, "%s %.4s %.0f", b->call, b->grid, (double)snr_db);
        ui_wspr_spot(spot, snr_db, t);
    }
}

typedef struct { int band, beacon, dashes; float snr_db; } dfr_ncdxf_t;
static void dfh_ncdxf(void *p, uint32_t n) { (void)n; const dfr_ncdxf_t *b = p; on_ncdxf(b->band, b->beacon, b->dashes, b->snr_db, NULL); }
static void dfr_ncdxf(int band, int beacon, int dashes, float snr_db, void *u)
{
    if (!in_stream()) { on_ncdxf(band, beacon, dashes, snr_db, u); return; }
    const dfr_ncdxf_t b = { band, beacon, dashes, snr_db };
    dfr_put(dfh_ncdxf, &b, sizeof b, NULL, 0);
}

/* the info strip: who is on the air now, and for how long ("VK6RBP 7s") */
static void ncdxf_work(void)
{
    if (!s_ncdxf) return;
    char info[sizeof s_st.dec_info];
    const int band = ncdxf_band_now();
    int left;
    if (!s_clock_set) snprintf(info, sizeof info, "set clock");
    else if (band < 0) snprintf(info, sizeof info, "tune a beacon");
    else snprintf(info, sizeof info, "%s %ds", ncdxf_beacons[ncdxf_on_air(band, utc_now_ms(), &left)].call, (left + 999) / 1000);
    if (strcmp(info, s_st.dec_info)) snprintf(s_st.dec_info, sizeof s_st.dec_info, "%s", info);
}

/* "from home" part of a balloon line: distance, bearing, elevation (needs `qth`) */
static void look_text(char *o, size_t n, double lat, double lon, double alt_m)
{
    double hl, ho;
    if (!s_set.qth[0] || !geo_locator_to_latlon(s_set.qth, &hl, &ho)) { snprintf(o, n, "set qth for range/bearing"); return; }
    geo_look_t g = geo_look(hl, ho, 0.0, lat, lon, alt_m);
    snprintf(o, n, "%.1f km  brg %03.0f  el %.1f", g.dist_km, g.bearing_deg, g.elev_deg);
}

static void on_rs41(const rs41_frame_t *f, void *u)
{
    (void)u;
    char l1[64], l2[64], l3[64], lk[40];
    snprintf(l1, sizeof l1, "RS41 %s #%lu%s", f->serial[0] ? f->serial : "?", (unsigned long)f->frame,
             f->burstkill == 1 ? " BK" : "");
    if (f->have_pos) {
        snprintf(l2, sizeof l2, "%.5f %.5f %.0fm %+.1fm/s", f->lat, f->lon, f->alt_m, f->climb);
        look_text(lk, sizeof lk, f->lat, f->lon, f->alt_m);
        snprintf(l3, sizeof l3, "%s  %+.1fk", lk, f->freq_offset_hz / 1000.0f);
    } else {
        snprintf(l2, sizeof l2, "no GPS position yet");
        snprintf(l3, sizeof l3, "SNR %.0f dB  off %+.1f kHz", f->snr_db, f->freq_offset_hz / 1000.0f);
    }
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); ui_decode_line(l3);
    if (f->have_pos) ui_geo_set(f->lat, f->lon);
    rtt_printf("RS41 %s #%lu %.5f %.5f %.0fm %.1fm/s %.0fdeg %+.1fm/s sv%d rs%d/%d snr%.1fdB off%+.0fHz fq%lu batt%.1fV%s\n",
               f->serial, (unsigned long)f->frame, f->have_pos ? f->lat : 0.0, f->have_pos ? f->lon : 0.0,
               f->have_pos ? f->alt_m : 0.0, f->vel_h, f->heading, f->climb, f->sats, f->rs_errors[0], f->rs_errors[1],
               f->snr_db, f->freq_offset_hz, (unsigned long)f->tx_freq_khz, f->batt_v, f->burstkill == 1 ? " burstkill" : "");
}

static void on_imet(const imet_frame_t *f, void *u)
{
    (void)u;
    char l1[64], l2[64], l3[64], lk[40];
    if (f->have_ptu) snprintf(l1, sizeof l1, "iMet #%u %.1fC %.0f%% %.0fhPa", f->frame, (double)f->temp_c, (double)f->rh, (double)f->press_hpa);
    else snprintf(l1, sizeof l1, "iMet %02d:%02d:%02d", f->hour, f->min, f->sec);
    if (f->fix) {
        snprintf(l2, sizeof l2, "%.5f %.5f %.0fm %+.1fm/s", f->lat, f->lon, (double)f->alt_m, (double)f->climb);
        look_text(lk, sizeof lk, f->lat, f->lon, f->alt_m);
        snprintf(l3, sizeof l3, "%s  sv%d", lk, f->sats);
    } else {
        snprintf(l2, sizeof l2, "no GPS fix yet (0 satellites)");
        l3[0] = 0;
    }
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); if (l3[0]) ui_decode_line(l3);
    if (f->fix) ui_geo_set(f->lat, f->lon);
    if (f->fix) rtt_printf("IMET #%u %02d:%02d:%02d %.5f %.5f %.0fm %+.1fm/s sv%d", f->have_ptu ? f->frame : 0u, f->hour, f->min, f->sec,
                           f->lat, f->lon, (double)f->alt_m, (double)f->climb, f->sats);
    else rtt_printf("IMET #%u %02d:%02d:%02d no fix", f->have_ptu ? f->frame : 0u, f->hour, f->min, f->sec);
    if (f->have_ptu) rtt_printf(" T%.2fC U%.1f%% P%.2fhPa batt%.1fV", (double)f->temp_c, (double)f->rh, (double)f->press_hpa, (double)f->batt_v);
    rtt_printf(" dc%+.0fHz\n", (double)f->freq_offset_hz);
}

static void on_c50(const c50_frame_t *f, void *u)
{
    (void)u;
    char l1[64], l2[64], l3[64], lk[40], sn[16] = "?", tp[32] = "";
    if (f->have_serial) snprintf(sn, sizeof sn, "%lu", (unsigned long)f->serial);
    if (f->have_temp) snprintf(tp, sizeof tp, " %.1fC", (double)f->temp_c);
    if (f->have_rh) snprintf(tp + strlen(tp), sizeof tp - strlen(tp), " %.0f%%", (double)f->rh);
    snprintf(l1, sizeof l1, "C50 %s%s", sn, tp);
    if (f->have_pos) {
        snprintf(l2, sizeof l2, "%.5f %.5f %.0fm %+.1fm/s", f->lat, f->lon, (double)f->alt_m, (double)f->climb);
        look_text(lk, sizeof lk, f->lat, f->lon, f->alt_m);
        snprintf(l3, sizeof l3, "%s", lk);
    } else {
        snprintf(l2, sizeof l2, "%.0fm %+.1fm/s, no position yet", (double)f->alt_m, (double)f->climb);
        l3[0] = 0;
    }
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); if (l3[0]) ui_decode_line(l3);
    if (f->have_pos) ui_geo_set(f->lat, f->lon);
    rtt_printf("C50 %s", sn);
    if (f->have_date) rtt_printf(" %04d-%02d-%02d", f->year, f->month, f->day);
    if (f->have_time) rtt_printf(" %02d:%02d:%02d", f->hour, f->min, f->sec);
    if (f->have_pos) rtt_printf(" %.5f %.5f", f->lat, f->lon);
    rtt_printf(" %.1fm %+.1fm/s", (double)f->alt_m, (double)f->climb);
    if (f->have_temp) rtt_printf(" T%.2fC", (double)f->temp_c);
    if (f->have_rh) rtt_printf(" U%.1f%%", (double)f->rh);
    rtt_printf(" dc%+.0fHz\n", (double)f->freq_offset_hz);
}

static void on_horus(const horus_rx_packet_t *p, void *u)
{
    (void)u;
    char l1[64], l2[64], l3[64], lk[40], id[28];
    if (p->callsign[0]) snprintf(id, sizeof id, "%s", p->callsign);
    else snprintf(id, sizeof id, "ID %u", (unsigned)p->payload_id);
    const char *fmt = p->fmt == HORUS_FMT_V1 ? "v1" : p->fmt == HORUS_FMT_V2 ? "v2" : "RTTY";
    if (p->hour >= 0) snprintf(l1, sizeof l1, "%s %s #%lu %02d:%02d:%02d", fmt, id, (unsigned long)p->seq, p->hour, p->min, p->sec);
    else snprintf(l1, sizeof l1, "%s %s #%lu", fmt, id, (unsigned long)p->seq);
    bool pos = !isnan(p->lat) && !isnan(p->lon);
    if (pos) snprintf(l2, sizeof l2, "%.5f %.5f %.0fm", p->lat, p->lon, isnan(p->alt_m) ? 0.0 : (double)p->alt_m);
    else snprintf(l2, sizeof l2, "no position");
    if (pos) look_text(lk, sizeof lk, p->lat, p->lon, isnan(p->alt_m) ? 0.0 : (double)p->alt_m);
    else lk[0] = 0;
    snprintf(l3, sizeof l3, "%s%sSNR %.0f %+.0fHz", lk, lk[0] ? "  " : "", (double)p->snr_db, (double)p->foff_hz);
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); ui_decode_line(l3);
    if (pos) ui_geo_set(p->lat, p->lon);
    rtt_printf("HORUS %s %s seq %lu %02d:%02d:%02d %.5f %.5f %.0fm %.0fkm/h sv%d %.1fC %.2fV snr%.1fdB tones %.0f..%.0fHz off%+.0fHz fec%d%s\n",
               fmt, id, (unsigned long)p->seq, p->hour, p->min, p->sec, pos ? p->lat : 0.0, pos ? p->lon : 0.0,
               isnan(p->alt_m) ? 0.0 : (double)p->alt_m, isnan(p->speed_kmh) ? 0.0 : (double)p->speed_kmh, p->sats,
               isnan(p->temp_c) ? 0.0 : (double)p->temp_c, isnan(p->batt_v) ? 0.0 : (double)p->batt_v, (double)p->snr_db,
               (double)p->tone_hz[0], (double)p->tone_hz[p->n_tones > 0 ? p->n_tones - 1 : 0], (double)p->foff_hz,
               p->fec_corrected, p->crc_ok ? "" : " CRC BAD");
    if (p->fmt == HORUS_FMT_RTTY) rtt_printf("  $$%s\n", p->text);
}

DFR_STRUCT(horus, horus_rx_packet_t)

static void horus_stop(void) { horus_rx_destroy(s_horus); s_horus = NULL; }

static bool horus_start(void)
{
    horus_stop();
    horus_rx_cfg_t c; horus_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    s_horus = horus_rx_create(&c, dfr_horus, NULL);
    if (s_horus) rtt_printf("horus: %lu bytes of heap; USB, dial ~1.5 kHz below the payload frequency\n",
                            (unsigned long)horus_rx_mem_bytes(&c));
    return s_horus != NULL;
}

/* 32 kHz I/Q taps (dsp/sonde_iq.c) for the decoders that demodulate themselves:
 * SONDE (RS41), POCSAG, AIS (two channels), M17. */
static void siq_stop(void)
{
    if (!s_siq_ring && !s_siq2_ring) return;
    iq_lock();                                       /* the stream task reads these rings */
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);              /* not inside sonde_iq_process */
    sonde_iq_enable(&s_siq, 0);
    sonde_iq_attach(&s_siq, NULL, 0);
    sonde_iq_enable(&s_siq2, 0);
    sonde_iq_attach(&s_siq2, NULL, 0);
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    free(s_siq_ring); s_siq_ring = NULL;
    free(s_siq2_ring); s_siq2_ring = NULL;
    iq_unlock();
}

/* The 32 kHz tap is shared by the decoders that use it and the narrow spectrum views
 * (20/10/5 kHz). s_siq_dec: a decoder uses it; s_siq_spec: a narrow view uses it
 * (siq_spec_update). Leaving the view keeps it for the decoder; a decoder change (sonde_stop)
 * stops it, and a narrow view opens it again on the next pass of the main loop. */
static bool s_siq_dec, s_siq_spec;
static uint32_t s_siq_n;                          /* s_siq_ring's length (samples) */

static bool siq_open_locked(bool two, uint32_t n);
static bool siq_open(bool two, uint32_t n)
{
    iq_lock();
    const bool ok = siq_open_locked(two, n);
    iq_unlock();
    return ok;
}
static bool siq_open_locked(bool two, uint32_t n)
{
    siq_stop();
    s_siq_n = n;
    s_siq_ring = malloc(n * sizeof *s_siq_ring);
    if (two) s_siq2_ring = malloc(SIQ_RING * sizeof *s_siq2_ring);
    if (!s_siq_ring || (two && !s_siq2_ring)) { siq_stop(); return false; }
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);
    sonde_iq_attach(&s_siq, s_siq_ring, n);
    sonde_iq_flush(&s_siq);
    sonde_iq_enable(&s_siq, 1);
    if (two) {
        sonde_iq_attach(&s_siq2, s_siq2_ring, SIQ_RING);
        sonde_iq_flush(&s_siq2);
        sonde_iq_enable(&s_siq2, 1);
    }
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    siq_set_shifts();
    return true;
}

/* a decoder's start: the tap as it is if the spectrum already runs it (one ring) */
static bool siq_start(bool two)
{
    if (s_siq_ring && !two && !s_siq2_ring && s_siq_n == SIQ_RING) { sonde_iq_flush(&s_siq); s_siq_dec = true; return true; }
    s_siq_dec = siq_open(two, SIQ_RING);
    return s_siq_dec;
}

static bool narrow_view(void);
/* every pass of the main loop: the tap on while a narrow view shows, off after it unless a
 * decoder uses it. The view needs 4127 samples at most: with a big decoder in the heap (FT8
 * leaves ~23 KB) it makes do with half a ring (16 KB); no heap at all: try again each second */
static void siq_spec_update(uint32_t now)
{
    static uint32_t tried;
    const bool want = narrow_view();
    if (want && !s_siq_ring) {
        if (tried && now - tried < 1000u) return;
        tried = now | 1u;
        s_siq_spec = siq_open(false, SIQ_RING) || siq_open(false, SIQ_RING / 2);
    }
    else if (want) { s_siq_spec = true; tried = 0; }
    else if (s_siq_spec) { s_siq_spec = false; if (!s_siq_dec) siq_stop(); }
}

#if COOEE_NN
/* ---- CW-DEEP: the DeepCW neural CW decoder (decoders/deepcw_rx.c), ~250 KB of heap */
static deepcw_rx_t *s_deepcw;
static void *s_deepcw_mem;
static uint32_t s_deepcw_cyc;                    /* CPU cycles in deepcw_rx_poll since the last report */

static void deepcw_stop(void)
{
    free(s_deepcw_mem); s_deepcw_mem = NULL; s_deepcw = NULL;
}

static bool deepcw_start(void)
{
    deepcw_stop();
    deepcw_rx_cfg_t c; deepcw_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    c.max_seconds = 8.0f;
    int m = s_set.mode;
    if (m == DM_CW || m == DM_USB || m == DM_LSB) {     /* search the passband, within 200..1500 Hz */
        float lo = s_set.bw_lo[m], hi = s_set.bw_hi[m];
        c.search_lo_hz = lo < 200 ? 200 : lo > 1400 ? 1400 : lo;
        c.search_hi_hz = hi > 1500 ? 1500 : hi < c.search_lo_hz + 50 ? c.search_lo_hz + 50 : hi;
    }
    size_t sz = deepcw_rx_size(&c);
    s_deepcw_mem = malloc(sz);
    if (!s_deepcw_mem) { rtt_printf("CW-DEEP: no heap for %lu bytes\n", (unsigned long)sz); return false; }
    s_deepcw = deepcw_rx_init(s_deepcw_mem, &c, on_text, NULL);
    if (!s_deepcw) { rtt_printf("CW-DEEP: model blob bad\n"); deepcw_stop(); return false; }
    s_deepcw_cyc = 0;
    rtt_printf("CW-DEEP: %lu bytes of heap, %.0f s window, pitch search %.0f-%.0f Hz\n", (unsigned long)sz,
               (double)c.max_seconds, (double)c.search_lo_hz, (double)c.search_hi_hz);
    return true;
}

/* model work: steps until ~8 ms are used (one step is at most ~15 ms) */
static void deepcw_work(void)
{
    if (!s_deepcw) return;
    uint32_t c0 = DWT->CYCCNT, lim = clock_cpu_hz() / 125u;
    do deepcw_rx_poll(s_deepcw, 1);
    while (deepcw_rx_busy(s_deepcw) && DWT->CYCCNT - c0 < lim);
    s_deepcw_cyc += DWT->CYCCNT - c0;
    deepcw_rx_status_t st; deepcw_rx_get_status(s_deepcw, &st);
    if (s_st.decoder_busy != st.locked) s_st.decoder_busy = st.locked;   /* "CW-DEEP *" while a signal is tracked */
}

/* ---- RTTY-DEEP: our neural RTTY model (decoders/rttynn_rx.c), ~270 KB of heap */
static rttynn_rx_t *s_rttynn;
static void *s_rttynn_mem;
static uint32_t s_rttynn_cyc;                    /* CPU cycles in rttynn_rx_poll since the last report */

static void rttynn_stop(void)
{
    free(s_rttynn_mem); s_rttynn_mem = NULL; s_rttynn = NULL;
}

static float s_rttynn_centre;                    /* the tones RTTY-DEEP runs on */
static bool  s_rttynn_rev;
static bool rttynn_start(float centre_hz, bool reverse)
{
    rttynn_stop();
    rttynn_rx_cfg_t c; rttynn_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    c.centre_hz = centre_hz;
    c.reverse = reverse;
    s_rttynn_centre = centre_hz; s_rttynn_rev = reverse;
    size_t sz = rttynn_rx_size(&c);
    s_rttynn_mem = malloc(sz);
    if (!s_rttynn_mem) { rtt_printf("RTTY-DEEP: no heap for %lu bytes\n", (unsigned long)sz); return false; }
    s_rttynn = rttynn_rx_init(s_rttynn_mem, &c, on_text, NULL);
    if (!s_rttynn) { rtt_printf("RTTY-DEEP: model blob bad\n"); rttynn_stop(); return false; }
    s_rttynn_cyc = 0;
    rtt_printf("RTTY-DEEP: %lu bytes of heap, %.0f s window every %.0f s, centre %.0f Hz, mark %s\n", (unsigned long)sz,
               (double)c.window_s, (double)c.hop_s, (double)centre_hz, reverse ? "upper" : "lower");
    return true;
}

/* model work: steps until ~8 ms are used (one step is at most ~3M instructions) */
static void rttynn_work(void)
{
    if (!s_rttynn) return;
    uint32_t c0 = DWT->CYCCNT, lim = clock_cpu_hz() / 125u;
    do rttynn_rx_poll(s_rttynn, 1);
    while (rttynn_rx_busy(s_rttynn) && DWT->CYCCNT - c0 < lim);
    s_rttynn_cyc += DWT->CYCCNT - c0;
    rttynn_rx_status_t st; rttynn_rx_get_status(s_rttynn, &st);
    if (s_st.decoder_busy != st.active) s_st.decoder_busy = st.active;   /* "RTTY-DEEP *" while text comes */
}
#define NN_ON(p) (p)
#else                                           /* a build without the neural decoders */
#define NN_ON(p) false
static void deepcw_stop(void) {}
static void rttynn_stop(void) {}
#endif

/* RTTY: what the detector found, on the main screen ("45/170 rev"); with RTTY-DEEP
 * chosen, the model runs while the signal is 45.45 Bd / 170 Hz (restarted on the
 * found centre and polarity), classic RTTY copies anything else. */
static uint32_t s_rtty_gen;
static bool s_rtty_rev;
#if COOEE_NN
static bool s_rttynn_failed;
#endif
static void rtty_work(void)
{
    if (s_set.decoder != DEC_RTTY || !s_rtty) return;
    rtty_guides();
    rtty_auto_status_t st;
    iq_lock(); rtty_auto_get_status(s_rtty, &st); iq_unlock();   /* the stream task runs it */
    if (!st.locked) {
        if (strcmp(s_st.dec_info, "search")) snprintf(s_st.dec_info, sizeof s_st.dec_info, "search");
        return;
    }
    if (st.gen != s_rtty_gen || st.reversed != s_rtty_rev) {
        s_rtty_gen = st.gen; s_rtty_rev = st.reversed;
        snprintf(s_st.dec_info, sizeof s_st.dec_info, "%.0f/%.0f%s", (double)st.baud, (double)st.shift_hz, st.reversed ? " rev" : "");
        rtt_printf("RTTY: %.2f Bd, shift %.0f Hz, tones %.0f / %.0f Hz, mark %s\n", (double)st.baud, (double)st.shift_hz,
                   (double)(st.centre_hz - 0.5f * st.shift_hz), (double)(st.centre_hz + 0.5f * st.shift_hz),
                   st.reversed ? "upper" : "lower");
    }
#if COOEE_NN
    if (!s_set.rtty_deep) return;
    bool fits = fabsf(st.baud - 45.45f) < 0.5f && st.shift_hz == 170.0f;
    if (fits && !s_rttynn_failed && (!s_rttynn || fabsf(st.centre_hz - s_rttynn_centre) > 10.0f || st.reversed != s_rttynn_rev)) {
        bool ok = rttynn_start(st.centre_hz, st.reversed);
        rtty_auto_mute(s_rtty, ok);
        if (!ok) { s_rttynn_failed = true; rtt_printf("decoder: RTTY-DEEP start failed: classic RTTY instead\n"); }
    } else if (!fits && s_rttynn) {
        rttynn_stop(); s_st.decoder_busy = false;
        rtty_auto_mute(s_rtty, false);
        rtt_printf("RTTY-DEEP: the signal is not 45.45 Bd / 170 Hz: classic RTTY copies it\n");
    }
#endif
}

/* wait up to ms for a flag the ISR sets (the main loop is held: kick the watchdog) */
static bool wait_flag(volatile bool *f, uint32_t ms)
{
    uint32_t t0 = board_millis();
    while (!*f) { wdg_kick(); if (board_millis() - t0 > ms) return false; rtos_sleep_ms(1); }
    return true;
}

/* The wide views' blocks: taken from the heap on entering one (after the decoder has stopped) and
 * given back on leaving (before a decoder starts again: FT8 needs nearly all of it). */
static void wide_mem(bool want)
{
    if (want == (s_wmem != NULL)) return;
    pan_lock();                                      /* the pan task may be reading the blocks */
    wide_cancel();
    if (s_wsw_stage == WS_DONE) s_wsw_stage = WS_IDLE;
    if (want) {
        s_wmem = malloc((SPEC_WIDE_SEGS_MAX - 1) * sizeof s_snap);
        if (!s_wmem) { rtt_printf("wide spectrum: no heap for %u bytes\n", (unsigned)((SPEC_WIDE_SEGS_MAX - 1) * sizeof s_snap)); pan_unlock(); return; }
        for (int k = 1; k < SPEC_WIDE_SEGS_MAX; ++k) s_wseg[k] = (int16_t *)s_wmem + (size_t)(k - 1) * (sizeof s_snap / sizeof s_snap[0]);
    } else {
        free(s_wmem); s_wmem = NULL;
        for (int k = 1; k < SPEC_WIDE_SEGS_MAX; ++k) s_wseg[k] = NULL;
    }
    pan_unlock();
}

/* Wide spectrum: start a sweep (the ISR runs it: 4 blocks = 51 ms, or 8 = 102 ms), and turn a finished
 * one into columns. The off-home blocks also reach the receiver (its audio is muted), the RF AGC too. */
static void wide_start(void)
{
    if (!s_wmem) return;
    const int n = zoom_wide_segs(s_set.zoom);
    uint32_t lo = tuner_lo_hz(s_set.freq_hz, if_shift());
    int64_t corr = (int64_t)lo * s_set.fcorr_hz / 100000000LL;
    s_wsw_g = (msi001_gain_t){ .if_gain_db = (uint8_t)eff_gain(), .lna_reduce = lna_on(&s_set, s_set.freq_hz), .mixer_reduce = s_set.mix_gr };
    s_wsw_home = (uint32_t)((int64_t)lo + corr);
    for (int k = 0; k < n; ++k) {
        s_wsw_lo[k] = tuner_seg_lo_hz(s_wsw_home, spec_fft_wide_seg_hz(k, n));
        s_wsw_off[k] = (int32_t)((int64_t)s_wsw_lo[k] - s_wsw_home);
    }
    s_wsw_n = n;
    __asm volatile ("" ::: "memory");                          /* the plan is written before the ISR may see START */
    s_wsw_stage = WS_START;
}

static void wide_columns(float *cols)
{
    for (int c = 0; c < SPEC_COLS; ++c) cols[c] = SPEC_NO_DATA_DB;
    const int n = s_wsw_n;
    for (int k = 0; k < n; ++k)
        spec_fft_columns_wide(s_wseg[k], SPEC_FFT_N, s_rx.iq_swap, s_rx.q_invert, n, -(float)s_wsw_off[k], cols);
}

/* ---- MONITOR > SCAN (see s_scan) ---- */
#define SCAN_STEP_HZ SPEC_WIDE_STEP_HZ
static uint32_t scan_step_hz(int k)              /* step k's centre (its LO) in this plan */
{
    return s_scan.from + (s_scan.plan ? 0u : SCAN_STEP_HZ / 2u) + (uint32_t)k * SCAN_STEP_HZ;
}
static int scan_steps(void)                      /* the steps that reach into from..to */
{
    const int64_t lo = (int64_t)scan_step_hz(0) - SCAN_STEP_HZ / 2;
    return (int)(((int64_t)s_scan.to - lo + SCAN_STEP_HZ - 1) / SCAN_STEP_HZ);
}
/* what the front end is set to for a frequency: a batch keeps one setting */
static uint32_t scan_fe_key(uint32_t hz)
{
    return fe_bpf_code(hz) | (uint32_t)fe_lf_code(hz) << 8 | (uint32_t)lna_on(&s_set, hz) << 16 |
           (uint32_t)fe_antenna_hiz(s_set.ant_hiz, hz) << 17 | (uint32_t)(lna_gr_db(hz) * 2.0f) << 18;
}
static void scan_batch_start(void)
{
    const int steps = scan_steps();
    if (s_scan.next >= steps) s_scan.next = 0;
    const uint32_t c0 = scan_step_hz(s_scan.next), key = scan_fe_key(c0);
    int n = 0;
    while (n < SPEC_WIDE_SEGS_MAX && s_scan.next + n < steps && scan_fe_key(scan_step_hz(s_scan.next + n)) == key) n++;
    fe_set_frequency(c0);                                       /* write on change only */
    fe_set_antenna(s_set.ant_hiz, c0);                          /* the relay (10 ms) only when it changes */
    s_wsw_g = (msi001_gain_t){ .if_gain_db = (uint8_t)eff_gain(), .lna_reduce = lna_on(&s_set, c0), .mixer_reduce = s_set.mix_gr };
    for (int k = 0; k < n; ++k) {
        uint32_t lo = scan_step_hz(s_scan.next + k);
        if (lo < SET_LO_MIN_HZ) lo = SET_LO_MIN_HZ;
        const int64_t corr = (int64_t)lo * s_set.fcorr_hz / 100000000LL;
        s_wsw_lo[k] = (uint32_t)((int64_t)lo + corr);
        s_scan.lo[k] = (uint32_t)((int64_t)msi001_realized_hz(s_wsw_lo[k]) - corr);
    }
    s_wsw_home = s_wsw_lo[n - 1];                               /* no way home: the next batch follows */
    s_wsw_n = n; s_scan.n = (uint16_t)n;
    s_scan.gain_db = front_gain_at(c0);
    __asm volatile ("" ::: "memory");                          /* the plan is written before the ISR may see START */
    s_wsw_stage = WS_START;
}
/* the pan task: a batch's blocks to x1 columns, all but each step's own 120 kHz (and from..to) blank */
static void scan_columns(int dc_reject, int iq_swap, int q_invert)
{
    /* the scan may have stopped after this job was posted: scan_sync frees the columns and the blocks
     * under pan_lock, which the pan task holds here. Without this check the columns went to NULL +
     * k x 1520 B, which is ITCM: the pan task's TCB at 0x840 was overwritten and the tick handler
     * faulted (on the radio, 2026-12-30: `scan off` during a 7.0-7.3 MHz scan, HardFault in
     * xTaskIncrementTick, bus fault at 0x499ce1ec). */
    if (!s_scan.cols || !s_scan.pos || !s_wmem) return;
    const float hpc = spec_fft_hz_per_col(1);
    spec_fft_dc_reject(dc_reject);
    for (int k = 0; k < s_scan.n; ++k) {
        float *const c = s_scan.cols + (size_t)k * SPEC_COLS;
        spec_fft_columns(s_wseg[k], iq_swap, q_invert, 1, 0.0f, c);
        spec_fft_peak_pos(1, 0.0f, s_scan.pos + (size_t)k * SPEC_COLS);   /* the monitor: carriers to a few Hz */
        for (int q = 0; q < SPEC_COLS; ++q) {
            const double f = (double)s_scan.lo[k] + ((double)q - SPEC_COLS / 2 + 0.5) * hpc;
            if (fabs(f - (double)s_scan.lo[k]) > SCAN_STEP_HZ / 2 || f < (double)s_scan.from || f > (double)s_scan.to ||
                f < (double)SET_FREQ_MIN_HZ) c[q] = SPEC_NO_DATA_DB;
        }
    }
}
/* the ui task: a finished batch to the monitor; at the end of a sweep, the other plan */
static void scan_take(void)
{
    if (s_wsw_stage == WS_DONE) s_wsw_stage = WS_IDLE;
    if (s_scan.st != UI_SCAN_RUN || !s_scan.cols) return;      /* stopped or listening meanwhile */
    const uint32_t now = board_millis();
    const float g = s_scan.gain_db + SMETER_CAL_DB, hpc = spec_fft_hz_per_col(1);
    for (int k = 0; k < s_scan.n; ++k) {
        float *const c = s_scan.cols + (size_t)k * SPEC_COLS;
        for (int q = 0; q < SPEC_COLS; ++q) if (c[q] > SPEC_NO_DATA_DB) c[q] -= g;   /* dBm, as spec_to_dbm */
        ui_mon_frame(c, s_scan.pos + (size_t)k * SPEC_COLS, SPEC_COLS, s_scan.lo[k], hpc, s_scan.lo[k], now);
    }
    s_scan.next = (uint16_t)(s_scan.next + s_scan.n);
    if (s_scan.next >= scan_steps()) {
        s_scan.next = 0; s_scan.plan ^= 1u;
        if (scan_time_sweep_end(&s_scan.tm, now)) { s_st.scan_sweep_ms = s_scan.tm.ms; ui_mon_look(s_scan.tm.ms); }
    }
}
/* the screen's scan state and range -> the sweep; blocks (the wide view's, 56 KB) and columns
 * (12 KB) from the heap while a scan is on (the decoders are off then: the monitor is on) */
static void scan_sync(void)
{
    uint32_t f0, f1;
    const int want = ui_scan(&f0, &f1);
    const bool range = f0 != s_scan.from || f1 != s_scan.to;
    if (want == s_scan.st && (want == UI_SCAN_OFF || !range)) return;
    if (want != UI_SCAN_OFF && !s_scan.cols) {
        wide_mem(true);
        pan_lock();
        s_scan.cols = malloc(SPEC_WIDE_SEGS_MAX * SPEC_COLS * (sizeof(float) + sizeof(int8_t)));
        s_scan.pos = s_scan.cols ? (int8_t *)(s_scan.cols + SPEC_WIDE_SEGS_MAX * SPEC_COLS) : NULL;
        pan_unlock();
        if (!s_wmem || !s_scan.cols) {
            rtt_printf("scan: no heap for its blocks\n");
            pan_lock(); free(s_scan.cols); s_scan.cols = NULL; s_scan.pos = NULL; pan_unlock();
            if (!zoom_wide(s_set.zoom)) wide_mem(false);
            ui_scan_cmd(UI_SCAN_OFF, 0, 0);
            return;
        }
    }
    wide_cancel();
    if (range || s_scan.st == UI_SCAN_OFF) {                    /* a new scan: from the start */
        s_scan.from = f0; s_scan.to = f1; s_scan.plan = 0; s_scan.next = 0;
        scan_time_reset(&s_scan.tm); s_st.scan_sweep_ms = 0;
    }
    s_scan.st = (uint8_t)want;
    if (want == UI_SCAN_RUN) {
        s_wide_mute = true;
        /* until a sweep is timed: 8 steps take ~130 ms (8 blocks of 12.8 ms, the FFTs, a block to start) */
        ui_mon_look(s_scan.tm.ms ? s_scan.tm.ms : (uint32_t)scan_steps() * 17u);
        rtt_printf("scan: %lu-%lu kHz, %d steps\n", (unsigned long)(f0 / 1000u), (unsigned long)(f1 / 1000u), scan_steps());
    } else {
        scan_time_pause(&s_scan.tm);                            /* LISTEN: this sweep is not timed */
        retune();                                               /* the dial: LO, filters, audio */
        if (want == UI_SCAN_OFF) {
            pan_lock(); free(s_scan.cols); s_scan.cols = NULL; s_scan.pos = NULL; pan_unlock();
            if (!zoom_wide(s_set.zoom)) wide_mem(false);
        }
    }
}
static void start_decoder(int dec);
/* the monitor on: the decoders stop (FT8 gives back its heap) before it takes its rows; off:
 * the scan's and the rows' heap is given back before a decoder starts again */
static void monitor_sync(void)
{
    const bool want = ui_mon_on();
    if (want && !s_mon_rows) {
        s_mon_rows = true;
        start_decoder(dec_run());                                /* none now */
        retune();                                                /* the view: RF, not FT8's audio scope */
        void *p = malloc(SIGMON_CAP * sizeof(sigmon_ent_t));
        if (!p) rtt_printf("monitor: no heap for %u bytes\n", (unsigned)(SIGMON_CAP * sizeof(sigmon_ent_t)));
        ui_mon_attach(p, p ? SIGMON_CAP : 0);
    }
    scan_sync();
    if (!want && s_mon_rows) {
        free(ui_mon_attach(NULL, 0));
        s_mon_rows = false;
        start_decoder(dec_run());
        retune();                                                /* the decoder's view again */
    }
}

/* console "iqshape": the receiver's response across the I/Q band, from the noise floor: 32 panorama
 * frames (x1, DC hump left in) averaged per column, then the median of each 4 kHz group (signals
 * do not count; the strongest column too), relative to the median of the middle +-40 kHz. With an
 * antenna or a 50 ohm load. */
static int cmp_f(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static void iq_shape_run(void);
static void iq_shape(void) { pan_lock(); iq_shape_run(); pan_unlock(); }   /* the pan task waits meanwhile */
static void iq_shape_run(void)
{
    wide_cancel(); apply_if_gain();
    __attribute__((section(".axisram"))) static float acc[SPEC_COLS], cols[SPEC_COLS];
    memset(acc, 0, SPEC_COLS * sizeof acc[0]);
    spec_fft_dc_reject(0);
    int n = 0;
    for (int k = 0; k < 32; ++k) {
        s_snap_ready = false; s_snap_req = true;
        if (!wait_flag(&s_snap_ready, 200)) break;
        spec_fft_columns(s_snap, s_rx.iq_swap, s_rx.q_invert, 1, 0.0f, cols);
        for (int c = 0; c < SPEC_COLS; ++c) acc[c] += powf(10.0f, cols[c] / 10.0f);
        n++;
        uint32_t t0 = board_millis(); while (board_millis() - t0 < 80) { wdg_kick(); rtos_sleep_ms(1); }   /* independent noise */
    }
    s_snap_ready = false;
    spec_fft_dc_reject(!s_set.dc_show);
    if (!n) { rtt_printf("iqshape: no I/Q\n"); return; }
    for (int c = 0; c < SPEC_COLS; ++c) acc[c] = 10.0f * log10f(acc[c] / n + 1e-20f);
    const float hpc = spec_fft_hz_per_col(1);
    float mid[SPEC_COLS]; int nm = 0;
    for (int c = 0; c < SPEC_COLS; ++c) { float f = (c - SPEC_COLS / 2 + 0.5f) * hpc; if (fabsf(f) < 40000.0f && fabsf(f) > 5000.0f) mid[nm++] = acc[c]; }
    qsort(mid, (size_t)nm, sizeof mid[0], cmp_f);
    const float ref = mid[nm / 2];
    rtt_printf("iqshape: noise floor relative to the middle (+-5..40 kHz), %d frames\n", n);
    for (int g = -20; g < 20; ++g) {
        float v[SPEC_COLS]; int m = 0;
        for (int c = 0; c < SPEC_COLS; ++c) { float f = (c - SPEC_COLS / 2 + 0.5f) * hpc; if (f >= g * 4000.0f && f < (g + 1) * 4000.0f) v[m++] = acc[c]; }
        if (!m) continue;
        qsort(v, (size_t)m, sizeof v[0], cmp_f);
        rtt_printf("  %+4d..%+4d kHz %+6.1f dB  (peak %+5.1f)\n", g * 4, (g + 1) * 4, (double)(v[m / 2] - ref), (double)(v[m - 1] - ref));
        wdg_kick();
    }
}

/* console "hoptest KHZ": how long after the tuner is told to move is the I/Q usable (dsp/hop_meas.h)?
 * Needs a steady carrier 3-70 kHz from the LO (a generator through an attenuator). 8 times: jump
 * KHZ up (the carrier leaves the band), wait 30 ms, start the capture, jump back home after its
 * first block, and time the carrier's return. Ends with a full retune(). Audio glitches meanwhile. */
static void hop_test_run(int khz);
static void hop_test(int khz) { pan_lock(); hop_test_run(khz); pan_unlock(); }   /* the pan task waits meanwhile */
static void hop_test_run(int khz)
{
    wide_cancel();
    const float fs = (float)HAL_SAI_FS_HZ;
    uint32_t lo = tuner_lo_hz(s_set.freq_hz, if_shift());
    int64_t corr = (int64_t)lo * s_set.fcorr_hz / 100000000LL;
    msi001_gain_t g = { .if_gain_db = (uint8_t)eff_gain(), .lna_reduce = lna_on(&s_set, s_set.freq_hz), .mixer_reduce = s_set.mix_gr };
    const uint32_t home = (uint32_t)((int64_t)lo + corr), away = home + (uint32_t)khz * 1000u;
    s_snap_ready = false; s_snap_req = true;
    if (!wait_flag(&s_snap_ready, 200)) { rtt_printf("hoptest: no I/Q\n"); return; }
    float f;
    float snr = hop_meas_find_tone(s_snap, SPEC_FFT_N, s_rx.iq_swap, s_rx.q_invert, fs, 3000.0f, 70000.0f, &f);
    s_snap_ready = false;
    if (snr < 25.0f) {
        rtt_printf("hoptest: no test carrier (strongest %.1f dB over the floor, at %+.0f Hz from the LO); put a steady carrier 3-70 kHz from the LO\n",
                   (double)snr, (double)f);
        return;
    }
    rtt_printf("hoptest: carrier at %+.0f Hz from the LO (%lu Hz), %.1f dB over the floor; jumps of %d kHz\n",
               (double)f, (unsigned long)(home - corr), (double)snr, khz);
    float sa = 0, ss = 0, mxa = 0, mxs = 0; int ok = 0;
    const float mhz = (float)clock_cpu_hz() / 1e6f;
    for (int rep = 0; rep < 8; ++rep) {
        msi001_tune(away, &g);
        uint32_t t0 = board_millis(); while (board_millis() - t0 < 30) { wdg_kick(); rtos_sleep_ms(1); }
        hop_meas_arm(&s_hop, f, fs, s_rx.iq_swap, s_rx.q_invert);
        uint32_t t1 = board_millis();
        while (s_hop.nblk < 1 && board_millis() - t1 < 100) { wdg_kick(); rtos_sleep_ms(1); }
        uint32_t c0 = DWT->CYCCNT;
        msi001_tune(home, &g);
        uint32_t c1 = DWT->CYCCNT;
        t1 = board_millis();
        while (!hop_meas_done(&s_hop) && board_millis() - t1 < 200) { wdg_kick(); rtos_sleep_ms(1); }
        if (!hop_meas_done(&s_hop)) { s_hop.armed = false; rtt_printf("  %d: capture timed out\n", rep + 1); continue; }
        hop_result_t r;
        hop_meas_analyse(&s_hop, c0, (float)clock_cpu_hz(), fs, &r);
        rtt_printf("  %d: write %.0f us; carrier back %.2f ms, settled (1 dB, 20 Hz) %.2f ms; final %.1f dBFS %+.1f Hz, away %.1f dBFS\n",
                   rep + 1, (double)((float)(c1 - c0) / mhz), (double)r.appear_ms, (double)r.settle_ms, (double)r.final_db,
                   (double)r.final_hz, (double)r.pre_db);
        if (r.settle_ms > r.appear_ms + 1.0f) {                 /* what broke the settled condition after the carrier was back */
            int shown = 0;
            for (int k = 1; k < HOP_WINS && shown < 8; ++k) {
                float ms, db, hz; hop_meas_window(&s_hop, k, c0, (float)clock_cpu_hz(), fs, &ms, &db, &hz);
                if (ms > r.appear_ms + 0.3f && ms < r.settle_ms && (fabsf(db - r.final_db) > 1.0f || fabsf(hz - r.final_hz) > 20.0f)) {
                    rtt_printf("     %.2f ms: %.1f dBFS %+.0f Hz\n", (double)ms, (double)db, (double)hz); shown++;
                }
            }
        }
        if (r.appear_ms >= 0 && r.settle_ms >= 0) {
            ok++; sa += r.appear_ms; ss += r.settle_ms;
            if (r.appear_ms > mxa) mxa = r.appear_ms;
            if (r.settle_ms > mxs) mxs = r.settle_ms;
        }
    }
    retune();
    if (ok) rtt_printf("hoptest: %d of 8 settled; carrier back mean %.2f ms (worst %.2f), settled mean %.2f ms (worst %.2f)\n",
                       ok, (double)(sa / ok), (double)mxa, (double)(ss / ok), (double)mxs);
    else rtt_printf("hoptest: never settled within the capture (%d ms)\n", (int)(HOP_BLKS * HOP_BLK_N * 1000 / HAL_SAI_FS_HZ));
}

#if COOEE_CNR
/* console "nrbench": the voice NR network (dsp/ap_cnr.c) on 200 hops (2 s) of noise and a
 * tone, timed per slice with the cycle counter. The audio interrupt keeps running, so the
 * smallest time of each slice is the clean figure; the mean includes preemption. */
static uint32_t nr_cyc(void) { return DWT->CYCCNT; }
static void nr_bench(void)
{
    ap_cnr_t *c = malloc(sizeof *c);
    if (!c || ap_cnr_init(c)) { rtt_printf("nrbench: no heap (%lu bytes)\n", (unsigned long)sizeof *c); free(c); return; }
    uint32_t mn[CNR_STEPS]; uint64_t tot = 0; uint32_t st = 1;
    for (int s = 0; s < CNR_STEPS; ++s) mn[s] = 0xFFFFFFFFu;
    float in[CNR_HOP], ph = 0.0f;
    const int H = 200;
    for (int h = 0; h < H; ++h) {
        for (int i = 0; i < CNR_HOP; ++i) {
            st = st * 1664525u + 1013904223u;
            ph += 0.3076f; if (ph > 6.2832f) ph -= 6.2832f;
            in[i] = 0.1f * sinf(ph) + 0.05f * ((float)(st >> 8) / 16777216.0f - 0.5f);
        }
        ap_cnr_begin(c, in);
        for (int s = 0; s < CNR_STEPS; ++s) {
            uint32_t c0 = DWT->CYCCNT;
            ap_cnr_work(c, 1);
            uint32_t dc = DWT->CYCCNT - c0;
            tot += dc; if (dc < mn[s]) mn[s] = dc;
        }
        wdg_kick();
    }
    float mhz = (float)clock_cpu_hz() / 1e6f;
    uint32_t sum = 0, big = 0;
    for (int s = 0; s < CNR_STEPS; ++s) { sum += mn[s]; if (mn[s] > big) big = mn[s]; }
    rtt_printf("nrbench: %s (%d int8 weights), per 10 ms hop: %.2f M cycles clean (%.1f %% of the CPU), mean %.2f M; largest slice %.2f ms\n  slices (k cycles):",
               CNR_MODEL_NAME, CNR_PARAMS_Q8, (double)(sum / 1e6f), (double)(sum * 100.0f / (mhz * 1e4f)),
               (double)((float)tot / H / 1e6f), (double)(big / mhz / 1000.0f));
    for (int s = 0; s < CNR_STEPS; ++s) rtt_printf(" %lu", (unsigned long)(mn[s] / 1000));
    rtt_printf("\n");
    uint32_t pt[6];
    ap_cnr_bench_parts(c, nr_cyc, pt);
    rtt_printf("  time slice parts (k cycles): t_ih %lu, t_hh %lu, t_fc %lu, GRU update %lu, layer norm %lu; t_ih matrix loop only %lu\n",
               (unsigned long)(pt[0] / 1000), (unsigned long)(pt[1] / 1000), (unsigned long)(pt[2] / 1000),
               (unsigned long)(pt[3] / 1000), (unsigned long)(pt[4] / 1000), (unsigned long)(pt[5] / 1000));
    free(c);
}
#endif

#if COOEE_NN
/* console "nnbench": one run of each neural network on a fixed 8 s input, timed with the
 * cycle counter (a repeatable measure of the M7 code, whatever is on the air). The
 * decoders are stopped for it (it needs their heap) and started again after. */
static void nn_bench_one(const char *name, void *net, bool cw, int T)
{
    uint64_t tot = 0; uint32_t mx = 0; int steps = 0;
    const char *mxs = "";
    struct { const char *n; uint32_t c; } sg[16]; int ns = 0;          /* cycles per stage */
    for (bool done = false; !done; ++steps) {
        const char *stn = cw ? deepcw_net_stage(net) : rttynn_net_stage(net);
        uint32_t c0 = DWT->CYCCNT;
        done = cw ? deepcw_net_step(net, 1) : rttynn_net_step(net, 1);
        uint32_t dc = DWT->CYCCNT - c0;
        tot += dc; if (dc > mx) { mx = dc; mxs = stn; }
        int k = 0;
        while (k < ns && sg[k].n != stn) ++k;
        if (k == ns && ns < 16) { sg[ns].n = stn; sg[ns].c = 0; ns++; }
        if (k < ns) sg[k].c += dc;
        wdg_kick();
    }
    float mhz = (float)clock_cpu_hz() / 1e6f;
    rtt_printf("nnbench: %s, %d frames (8 s): %.1f M cycles = %.0f ms in %d steps, largest step %.2f ms (%s)\n  ", name, T,
               (double)((float)tot / 1e6f), (double)((float)tot / mhz / 1000.0f), steps, (double)((float)mx / mhz / 1000.0f), mxs);
    for (int i = 0; i < ns; ++i) rtt_printf("%s %.0f ms%s", sg[i].n, (double)((float)sg[i].c / mhz / 1000.0f), i + 1 < ns ? ", " : "\n");
}

static void nn_bench(void)
{
    deepcw_stop(); rttynn_stop(); free(s_rtty); s_rtty = NULL;
    uint32_t st = 12345;
    {   /* CW-DEEP: 3 bins, a keyed tone in the middle one */
        const int T = 8 * 3200 / 48 + 1;
        size_t sz = deepcw_net_size(T);
        void *mem = malloc(sz + (size_t)T * 3 * 4);
        if (!mem) rtt_printf("nnbench: no heap for CW-DEEP (%lu bytes)\n", (unsigned long)sz);
        else {
            float *spec = (float *)(void *)((uint8_t *)mem + sz);
            for (int t = 0; t < T; ++t)
                for (int b = 0; b < 3; ++b) {
                    st = st * 1664525u + 1013904223u;
                    spec[t * 3 + b] = (b == 1 && (t / 9) % 3 != 2 ? 3.0f : 0.0f) + (float)(st >> 8) * (1.0f / 16777216.0f);
                }
            deepcw_net_t *net = deepcw_net_init(mem, T);
            if (net) { deepcw_net_begin(net, spec, T, NULL); nn_bench_one("CW-DEEP", net, true, T); }
            free(mem);
        }
    }
    {   /* RTTY-DEEP: 25 bins, noise with two tones */
        const int T = 1061;
        size_t sz = rttynn_net_size(T);
        void *mem = malloc(sz + (size_t)T * RTTYNN_NBINS * sizeof(rttynn_half_t));
        if (!mem) rtt_printf("nnbench: no heap for RTTY-DEEP (%lu bytes)\n", (unsigned long)sz);
        else {
            rttynn_half_t *ring = (rttynn_half_t *)(void *)((uint8_t *)mem + sz);
            for (int t = 0; t < T; ++t)
                for (int b = 0; b < RTTYNN_NBINS; ++b) {
                    st = st * 1664525u + 1013904223u;
                    float v = (float)(st >> 8) * (1.0f / 16777216.0f);
                    if (b == ((t / 3) % 2 ? 5 : 19)) v += 4.0f;
                    ring[t * RTTYNN_NBINS + b] = (rttynn_half_t)v;
                }
            rttynn_net_t *net = rttynn_net_init(mem, T);
            if (net) { rttynn_net_begin(net, ring, T, 0, T, NULL); nn_bench_one("RTTY-DEEP", net, false, T); }
            free(mem);
        }
    }
}
#endif

DFR_STRUCT(rs41, rs41_frame_t)
DFR_STRUCT(imet, imet_frame_t)
DFR_STRUCT(c50, c50_frame_t)

static void m17_voice_stop(void);

static void sonde_stop(void)
{
    rs41_rx_destroy(s_rs41); s_rs41 = NULL;
    imet_rx_destroy(s_imet); s_imet = NULL;
    c50_rx_destroy(s_c50); s_c50 = NULL;
    pocsag_rx_destroy(s_pocsag); s_pocsag = NULL;
    m17_rx_destroy(s_m17); s_m17 = NULL; s_st.decoder_busy = false;
    m17_voice_stop();                                /* after the receiver: it calls the voice */
    ism_rx_destroy(s_ism); s_ism = NULL;
    for (int i = 0; i < 2; ++i) { ais_rx_destroy(s_ais[i]); s_ais[i] = NULL; }
    free(s_ais_names); s_ais_names = NULL;
    free(s_wwv); s_wwv = NULL;
    /* the tap goes even while a narrow view shows: the next decoder takes its memory first (FT8
     * needs ~328 KB in one piece), and siq_spec_update opens the view's ring again after it */
    s_siq_dec = s_siq_spec = false;
    siq_stop();
}

static bool sonde_start(void)
{
    sonde_stop();
    bool ok;
    if (s_set.sonde_type == SONDE_IMET4) ok = (s_imet = imet_rx_create((float)SONDE_IQ_FS_OUT, dfr_imet, NULL)) != NULL;
    else if (s_set.sonde_type == SONDE_C50) ok = (s_c50 = c50_rx_create((float)SONDE_IQ_FS_OUT, dfr_c50, NULL)) != NULL;
    else ok = (s_rs41 = rs41_rx_create((float)SONDE_IQ_FS_OUT, dfr_rs41, NULL)) != NULL;
    if (!ok || !siq_start(false)) { sonde_stop(); return false; }
    return true;
}

static void on_pocsag(const pocsag_msg_t *m, void *u)
{
    (void)u;
    static const char *const T[] = { "TONE", "NUM", "ALPHA" };
    const char *ty = m->type <= POCSAG_ALPHA ? T[m->type] : "?";
    char b[300];
    snprintf(b, sizeof b, "\n%lu/%u %s", (unsigned long)m->address, (unsigned)m->function, m->text);
    ui_decode_text(b);
    rtt_printf("POCSAG%u %lu/%u %s%s err%u%s: %s\n", (unsigned)m->baud, (unsigned long)m->address, (unsigned)m->function,
               ty, m->inverted ? " inv" : "", (unsigned)m->errors, m->truncated ? " truncated" : "", m->text);
}

/* ---- SSTV: the decoder sends finished lines; we keep the picture (RGB565) for the UI */
static void sstv_on_start(const sstv_image_info_t *in, void *u)
{
    (void)u;
    s_sstv_w = in->width > 0 ? in->width : UI_SSTV_W;
    s_sstv_h = in->height > 0 ? in->height : UI_SSTV_H;
    memset(s_sstv_img, 0, UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img);
    ui_rows_d(0, UI_SSTV_H);
    char t[32]; snprintf(t, sizeof t, "SSTV %s", in->name);
    ui_text_d(0, t);
    ui_text_d(5, "");
    log_d("SSTV start: %s %dx%d (sent %d wide), VIS %d, offset %+.0f Hz\n", in->name, in->width, in->height,
          in->native_width, in->vis, (double)in->foff_hz);
}

static void sstv_on_line(int line, int width, const uint8_t *rgb, void *u)
{
    (void)u;
    int row = s_sstv_h > UI_SSTV_H ? line * UI_SSTV_H / s_sstv_h : line;   /* PD 120 etc.: 496 -> 256 rows */
    if (row < 0 || row >= UI_SSTV_H || width <= 0) return;
    uint16_t *d = s_sstv_img + (size_t)row * UI_SSTV_W;
    for (int x = 0; x < UI_SSTV_W; ++x) {
        const uint8_t *p = rgb + 3 * (x * width / UI_SSTV_W);
        d[x] = (uint16_t)(((p[0] & 0xf8) << 8) | ((p[1] & 0xfc) << 3) | (p[2] >> 3));
    }
    ui_rows_d(row, row + 1);
}

static void sstv_on_end(bool complete, int lines, void *u)
{
    (void)u;
    char t[32]; snprintf(t, sizeof t, "%s, %d lines", complete ? "complete" : "stopped", lines);
    ui_text_d(5, t);
    log_d("SSTV %s after %d lines\n", complete ? "complete" : "aborted", lines);
}

static void sstv_stop(void)
{
    ui_sstv_attach(NULL);
    sstv_rx_destroy(s_sstv); s_sstv = NULL;
    free(s_sstv_img); s_sstv_img = NULL;
}

static bool sstv_start(void)
{
    sstv_stop();
    sstv_rx_cfg_t c; sstv_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    static const sstv_rx_cbs_t cbs = { sstv_on_start, sstv_on_line, sstv_on_end };
    s_sstv_img = calloc(UI_SSTV_W * UI_SSTV_H, sizeof *s_sstv_img);
    s_sstv = s_sstv_img ? sstv_rx_create(&c, &cbs, NULL) : NULL;
    if (!s_sstv) { sstv_stop(); return false; }
    ui_sstv_attach(s_sstv_img);
    ui_sstv_text(0, "SSTV waiting");
    ui_sstv_text(1, "USB 14.230 / NFM 145.800");
    rtt_printf("sstv: %lu + %lu bytes of heap (decoder + picture)\n", (unsigned long)sstv_rx_mem_bytes(&c),
               (unsigned long)(UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img));
    return true;
}

/* ---- WEFAX: fax lines (320 px) are averaged into picture rows with the chart's own
 * aspect (IOC 576: pi * 576 = 1810 pixels per line, so 5.65 lines per 320-pixel row);
 * past the bottom the picture scrolls up. */
#define WF_LINES_PER_ROW (3.14159265f * 576.0f / (float)UI_SSTV_W)
static float s_wf_acc[UI_SSTV_W];
static int s_wf_n, s_wf_row, s_wf_rows_done;
static uint32_t s_wf_lines;

static void wefax_row_out(void)
{
    if (!s_wf_n) return;
    int row = s_wf_rows_done;
    if (row >= UI_SSTV_H) {                           /* scroll up one row */
        memmove(s_sstv_img, s_sstv_img + UI_SSTV_W, (size_t)(UI_SSTV_H - 1) * UI_SSTV_W * sizeof *s_sstv_img);
        row = UI_SSTV_H - 1;
    }
    uint16_t *d = s_sstv_img + (size_t)row * UI_SSTV_W;
    for (int x = 0; x < UI_SSTV_W; ++x) {
        unsigned g = (unsigned)(s_wf_acc[x] / (float)s_wf_n + 0.5f);
        if (g > 255) g = 255;
        d[x] = (uint16_t)(((g & 0xf8) << 8) | ((g & 0xfc) << 3) | (g >> 3));
        s_wf_acc[x] = 0;
    }
    s_wf_n = 0;
    if (s_wf_rows_done++ >= UI_SSTV_H) ui_rows_d(0, UI_SSTV_H);
    else ui_rows_d(row, row + 1);
}

static void wefax_clear(void)
{
    memset(s_sstv_img, 0xff, UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img);   /* white */
    memset(s_wf_acc, 0, sizeof s_wf_acc);
    s_wf_n = 0; s_wf_row = 0; s_wf_rows_done = 0; s_wf_lines = 0;
    ui_rows_d(0, UI_SSTV_H);
}

static void wefax_on_start(int ioc, void *u)
{
    (void)u;
    wefax_clear();
    ui_text_d(0, ioc ? "WEFAX chart (start tone)" : "WEFAX chart (phasing)");
    ui_text_d(1, ioc ? "start tone, then phasing" : "phasing");
    ui_text_d(2, ioc == 288 ? "IOC 288: drawn as 576" : "");
    ui_text_d(5, "");
    log_d("WEFAX: new chart (%s)\n", ioc ? (ioc == 576 ? "start tone, IOC 576" : "start tone, IOC 288") : "phasing");
}

static void wefax_on_line(const uint8_t *px, int width, void *u)
{
    (void)u;
    if (width != UI_SSTV_W) return;
    int row = (int)((float)s_wf_lines / WF_LINES_PER_ROW);
    if (row != s_wf_row) { wefax_row_out(); s_wf_row = row; }
    for (int x = 0; x < UI_SSTV_W; ++x) s_wf_acc[x] += px[x];
    s_wf_n++;
    s_wf_lines++;
    if (s_wf_lines % 20u == 0) {
        wefax_rx_status_t st; wefax_rx_get_status(s_wefax, &st);
        char t[32]; snprintf(t, sizeof t, "%s, line %lu", wefax_state_name(st.state), (unsigned long)s_wf_lines);
        ui_text_d(1, t);
    }
}

static void wefax_on_end(void *u)
{
    (void)u;
    wefax_row_out();
    char t[32]; snprintf(t, sizeof t, "complete, %lu lines", (unsigned long)s_wf_lines);
    ui_text_d(1, "done: waiting for the next");
    ui_text_d(5, t);
    log_d("WEFAX: stop tone after %lu lines\n", (unsigned long)s_wf_lines);
}

static void wefax_stop(void)
{
    if (!s_wefax) return;
    ui_sstv_attach(NULL);
    free(s_wefax); s_wefax = NULL;
    free(s_sstv_img); s_sstv_img = NULL;
}

static bool wefax_start(void)
{
    wefax_stop();
    s_wefax = malloc(sizeof *s_wefax);
    s_sstv_img = s_wefax ? malloc(UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img) : NULL;
    if (!s_sstv_img) { free(s_wefax); s_wefax = NULL; return false; }
    wefax_rx_cfg_t c; wefax_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT; c.width = UI_SSTV_W;
    static const wefax_rx_cbs_t cbs = { wefax_on_start, wefax_on_line, wefax_on_end };
    wefax_rx_init(s_wefax, &c, &cbs, NULL);
    wefax_clear();
    ui_sstv_attach(s_sstv_img);
    ui_sstv_text(0, "WEFAX 120 lpm, IOC 576");
    ui_sstv_text(1, "free-running");
    ui_sstv_text(3, "USB, dial 1.9 kHz below");
    ui_sstv_text(4, "BAND page 5: VMC, VMW");
    rtt_printf("wefax: %lu + %lu bytes of heap (decoder + picture)\n", (unsigned long)sizeof *s_wefax,
               (unsigned long)(UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img));
    return true;
}

/* ---- APRS: one line per packet: call, range/bearing from `qth`, text */
static void on_aprs(const aprs_packet_t *p, void *u)
{
    (void)u;
    char where[24] = "", line[96];
    double hl, ho;
    if (p->have_pos && s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho)) {
        geo_look_t g = geo_look(hl, ho, 0.0, p->lat, p->lon, 0.0);
        snprintf(where, sizeof where, " %.0fkm %03.0f", g.dist_km, g.bearing_deg);
    } else if (p->have_pos) snprintf(where, sizeof where, " %.3f %.3f", p->lat, p->lon);
    const char *text = p->type == APRS_T_MESSAGE ? p->comment : p->mice_msg && !p->comment[0] ? p->mice_msg : p->comment;
    if (p->type == APRS_T_OBJECT || p->type == APRS_T_ITEM)
        snprintf(line, sizeof line, "%s:%s%s %s", p->src, p->name, where, text);
    else if (p->type == APRS_T_MESSAGE)
        snprintf(line, sizeof line, "%s>%s %s", p->src, p->name, text);
    else snprintf(line, sizeof line, "%s%s %s", p->src, where, text);
    ui_decode_line(line);
    rtt_printf("APRS %s%s\n", p->monitor, p->fixed_bits ? " (repaired)" : "");
    if (p->have_pos)
        rtt_printf("  pos %.5f %.5f%s alt %.0f m, %.0f km/h %.0f deg\n", p->lat, p->lon, where,
                   isnan(p->alt_m) ? 0.0 : (double)p->alt_m, isnan(p->speed_kmh) ? 0.0 : (double)p->speed_kmh,
                   isnan(p->course_deg) ? 0.0 : (double)p->course_deg);
}

static void aprs_stop(void) { aprs_rx_destroy(s_aprs); s_aprs = NULL; }

DFR_STRUCT(aprs, aprs_packet_t)

static bool aprs_start(void)
{
    aprs_stop();
    aprs_rx_cfg_t c; aprs_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    s_aprs = aprs_rx_create(&c, dfr_aprs, NULL);
    if (s_aprs) rtt_printf("aprs: %lu bytes of heap; NFM 145.175 MHz (AU)\n", (unsigned long)aprs_rx_mem_bytes(&c));
    return s_aprs != NULL;
}

/* ---- AIS: ship names arrive in static reports (5, 19, 24), positions in others;
 * a small table puts names on position lines */

static const char *ais_name(uint32_t mmsi, const char *nm)
{
    if (!s_ais_names) return "";
    for (int i = 0; i < AIS_NAMES; ++i)
        if (s_ais_names[i].mmsi == mmsi) {
            if (nm && nm[0]) snprintf(s_ais_names[i].name, sizeof s_ais_names[i].name, "%s", nm);
            return s_ais_names[i].name;
        }
    if (!nm || !nm[0]) return "";
    ais_name_t *e = &s_ais_names[s_ais_next++ % AIS_NAMES];
    e->mmsi = mmsi; snprintf(e->name, sizeof e->name, "%s", nm);
    return e->name;
}

static void on_ais(const ais_msg_t *m, void *u)
{
    (void)u;
    for (int i = 0; i < m->n_nmea; ++i) rtt_printf("%s\n", m->nmea[i]);
    const char *nm = ais_name(m->mmsi, m->name);
    char line[96], where[24] = "";
    if (m->have_pos) {
        double hl, ho;
        if (s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho)) {
            geo_look_t g = geo_look(hl, ho, 0.0, m->lat, m->lon, 0.0);
            snprintf(where, sizeof where, " %.1fkm %03.0f", g.dist_km, g.bearing_deg);
        } else snprintf(where, sizeof where, " %.4f %.4f", m->lat, m->lon);
        char mv[24] = "";
        if (m->sog_kn >= 0.0f) snprintf(mv, sizeof mv, " %.1fkn", (double)m->sog_kn);
        if (m->sog_kn >= 0.1f && m->cog >= 0.0f) snprintf(mv + strlen(mv), sizeof mv - strlen(mv), " %03.0f", (double)m->cog);
        snprintf(line, sizeof line, "%c %09lu %s%s%s", m->channel, (unsigned long)m->mmsi, nm[0] ? nm : (m->type == 4 ? "BASE" : "?"), where, mv);
    } else if (m->name[0] || m->callsign[0] || m->destination[0])
        snprintf(line, sizeof line, "%c %09lu %s %s%s%s", m->channel, (unsigned long)m->mmsi, nm, m->callsign,
                 m->destination[0] ? " > " : "", m->destination);
    else snprintf(line, sizeof line, "%c %09lu type %u", m->channel, (unsigned long)m->mmsi, (unsigned)m->type);
    ui_decode_line(line);
}

DFR_STRUCT(ais, ais_msg_t)

static bool ais_start(void)
{
    sonde_stop();
    s_ais_names = calloc(AIS_NAMES, sizeof *s_ais_names);
    s_ais[0] = ais_rx_create((float)SONDE_IQ_FS_OUT, 'A', dfr_ais, NULL);
    s_ais[1] = ais_rx_create((float)SONDE_IQ_FS_OUT, 'B', dfr_ais, NULL);
    if (!s_ais_names || !s_ais[0] || !s_ais[1] || !siq_start(true)) { sonde_stop(); return false; }
    rtt_printf("ais: 2 x %lu bytes of heap; dial 162.000 MHz, channels A 161.975 / B 162.025\n",
               (unsigned long)ais_rx_state_size());
    return true;
}

/* ---- Meshtastic (LoRa LongFast, default channel key) */
static void on_mesh(const mesh_pkt_t *p, void *u)
{
    (void)u;
    rtt_printf("MESH %s (SF%d BW%d snr %.1f dB cfo %+.0f Hz)\n", p->summary, p->sf, p->bw_hz / 1000,
               (double)p->snr_db, (double)p->cfo_hz);
    if (p->undecodable) return;                       /* likely a CRC collision near the noise floor */
    char line[96], where[24] = "";
    double hl, ho;
    if (p->has_pos && s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho)) {
        geo_look_t g = geo_look(hl, ho, 0.0, p->lat, p->lon, 0.0);
        snprintf(where, sizeof where, " %.1fkm %03.0f", g.dist_km, g.bearing_deg);
    }
    if (p->decrypted && p->text[0]) {                 /* text: wrapped over the decode lines */
        char t[MESH_TEXT_MAX + 16];
        snprintf(t, sizeof t, "\n!%08lx: %s", (unsigned long)p->from, p->text);
        ui_decode_text(t);
        return;
    }
    if (p->decrypted && p->has_user) snprintf(line, sizeof line, "!%08lx %s (%s)", (unsigned long)p->from, p->long_name, p->short_name);
    else if (p->decrypted && p->has_pos)  snprintf(line, sizeof line, "!%08lx pos %.4f %.4f%s", (unsigned long)p->from, p->lat, p->lon, where);
    else snprintf(line, sizeof line, "%.60s", p->summary);
    ui_decode_line(line);
}

/* MESH: the payload pointer may point outside the packet (the encrypted bytes): the copy carries the
 * bytes after the packet, and the handler points the copy at them */
static void dfh_mesh(void *p, uint32_t n)
{
    mesh_pkt_t *m = p;
    m->payload = n > sizeof *m ? (const uint8_t *)p + sizeof *m : NULL;
    if (!m->payload) m->payload_len = 0;
    on_mesh(m, NULL);
}
static void dfr_mesh(const mesh_pkt_t *v, void *u)
{
    if (!in_stream()) { on_mesh(v, u); return; }
    int n = v->payload && v->payload_len > 0 ? v->payload_len : 0;
    if (n > LORA_MAX_PAYLOAD) n = LORA_MAX_PAYLOAD;
    dfr_put(dfh_mesh, v, sizeof *v, v->payload, (uint32_t)n);
}

static void mesh_stop(void)
{
    if (s_wiq_ring) {
        NVIC_DisableIRQ(DMA2_Stream5_IRQn);
        wide_iq_enable(&s_wiq, 0);
        wide_iq_attach(&s_wiq, NULL, 0);
        NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    }
    mesh_rx_destroy(s_mesh); s_mesh = NULL;
    free(s_wiq_ring); s_wiq_ring = NULL;
}

static bool mesh_start(void)
{
    mesh_stop();
    mesh_rx_cfg_t c; mesh_rx_default_cfg(&c);
    c.phy.chan_hz = 0.0f;                             /* the tap shifts the channel centre to 0 Hz */
    s_wiq_ring = malloc(WIQ_RING * sizeof *s_wiq_ring);
    s_mesh = s_wiq_ring ? mesh_rx_create(&c, dfr_mesh, NULL) : NULL;
    if (!s_mesh) { mesh_stop(); return false; }
    NVIC_DisableIRQ(DMA2_Stream5_IRQn);
    wide_iq_attach(&s_wiq, s_wiq_ring, WIQ_RING);
    wide_iq_flush(&s_wiq);
    wide_iq_enable(&s_wiq, 1);
    NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    siq_set_shifts();
    rtt_printf("mesh: %lu + %lu bytes of heap; LongFast 919.875 MHz (AU_915), default key\n",
               (unsigned long)mesh_rx_mem_bytes(s_mesh), (unsigned long)(WIQ_RING * sizeof *s_wiq_ring));
    return true;
}

/* M17: callsigns, META text and packets on the decode lines; the voice on the speaker */
static void on_m17(const m17_event_t *e, void *u)
{
    (void)u;
    static const char *const DT[4] = { "", "data", "voice", "voice+data" };
    char b[M17_PACKET_MAX + 80], via[40] = "";
    if (e->ext1[0]) snprintf(via, sizeof via, " (%s%s%s)", e->ext1, e->ext2[0] ? " via " : "", e->ext2);
    switch (e->kind) {
    case M17_EV_STREAM:
        snprintf(b, sizeof b, "\nM17 %s > %s %s%s%s%s", e->src, e->dst, DT[e->data_type & 3],
                 e->encryption ? " encrypted" : "", e->late ? " (joined)" : "", via);
        if (e->can) snprintf(b + strlen(b), sizeof b - strlen(b), " CAN %u", (unsigned)e->can);
        break;
    case M17_EV_TEXT:
        snprintf(b, sizeof b, "\nM17 %s: %s", e->src, e->text);
        break;
    case M17_EV_STREAM_END:
        snprintf(b, sizeof b, "\nM17 %s end, %.1f s", e->src, e->frames * 0.04);
        break;
    default:
        if (e->proto == 5) snprintf(b, sizeof b, "\nM17 %s > %s%s: %s", e->src, e->dst, via, e->text);
        else snprintf(b, sizeof b, "\nM17 %s > %s%s: packet type %lu, %u bytes", e->src, e->dst, via,
                      (unsigned long)e->proto, (unsigned)e->len);
        break;
    }
    ui_decode_text(b);
    rtt_printf("M17%s, offset %+.0f Hz, FEC-corrected bits %.1f %%\n", b, (double)e->freq_offset_hz, (double)(e->ber * 100));
}

DFR_STRUCT(m17, m17_event_t)

/* the receiver's events, in its context (the stream task, or the ui task in a retune's reset): a
 * stream mutes the FM audio for its voice until it ends; the events go on to the ui task */
static void m17_rx_event(const m17_event_t *e, void *u)
{
    m17_voice_t *const v = u;
    if (v && e->kind == M17_EV_STREAM) m17_voice_begin(v);
    if (v && e->kind == M17_EV_STREAM_END) m17_voice_end(v);
    dfr_m17(e, NULL);
}
/* M17 voice decodes in its own task (priority 1, with deco and pan, below the ui task), on a stack from
 * the heap held only while M17 runs: Codec 2's 1600 decode is 17.1 KB deep and codec2_create 8.3 KB
 * (-fcallgraph-info=su on the M7), m17_voice_work 1.9 KB more. About 1 ms of Codec 2 a 40 ms frame. */
#define M17V_STACK 21504u
static void *s_m17v_mem;                             /* its stack, then its TCB */
static TaskHandle_t s_m17v_task;
static void m17v_task(void *arg)
{
    m17_voice_t *const v = arg;
    for (;;) {
        rtos_wd_arm(false);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        rtos_wd_arm(true);
        (void)m17_voice_work(v);
    }
}
/* a voice frame (stream task): queued for the voice task, which it wakes */
static void m17_rx_voice(const uint8_t payload[16], uint8_t data_type, float ber, void *u)
{
    m17_voice_frame((m17_voice_t *)u, payload, data_type, ber);
    if (s_m17v_task) xTaskNotifyGive(s_m17v_task);
}

/* M17 voice goes (sonde_stop, under the I/Q lock: no frame comes meanwhile): the audio interrupt lets
 * go first, then the task is deleted (it holds no lock: the heap lock stops the scheduler, so it is
 * never preempted inside malloc), then the memory is freed */
static void m17_voice_stop(void)
{
    m17_voice_t *const v = s_m17v;
    __disable_irq(); s_m17v = NULL; __enable_irq();
    rtos_task_remove(s_m17v_task); s_m17v_task = NULL;
    free(s_m17v_mem); s_m17v_mem = NULL;
    m17_voice_destroy(v);
}


static bool m17_start(void)
{
    sonde_stop();
    m17_voice_t *v = m17_voice_create();             /* without it (heap): callsigns and packets only */
    if (v) {
        s_m17v_mem = malloc(M17V_STACK + sizeof(StaticTask_t));   /* 8-byte aligned: the stack's base */
        s_m17v_task = s_m17v_mem ? rtos_task_spawn(m17v_task, "m17v", 1, s_m17v_mem, M17V_STACK,
                                                   (uint8_t *)s_m17v_mem + M17V_STACK, v, 3000u) : NULL;
        if (!s_m17v_task) { free(s_m17v_mem); s_m17v_mem = NULL; m17_voice_destroy(v); v = NULL; }
    }
    s_m17 = m17_rx_create((float)SONDE_IQ_FS_OUT, m17_rx_event, v);
    if (v) s_m17v = v;                               /* sonde_stop frees it with the receiver */
    if (!s_m17 || !siq_start(false)) { sonde_stop(); return false; }
    if (v) m17_rx_set_voice_cb(s_m17, m17_rx_voice, v);
    rtt_printf("m17: %lu + %lu + %lu bytes of heap and Codec 2's; NFM channel, link setup, packets%s\n", (unsigned long)m17_rx_state_size(),
               (unsigned long)m17_voice_mem_bytes(), (unsigned long)(M17V_STACK + sizeof(StaticTask_t)), v ? ", voice" : ", no voice (heap)");
    return true;
}

/* ISM 433.92 MHz (OOK, from DL8LDN): decoded sensors and remotes, and a one-line analysis of
 * other pulse trains. +-10 kHz from the 32 kHz I/Q; wider from the 160 kHz I/Q (the ring and
 * the tap are MESH's: start_decoder's mesh_stop() frees them). */
static void on_ism(const char *line, void *u)
{
    (void)u;
    int64_t t = utc_now_ms() % 86400000;
    if (t < 0) t += 86400000;
    char b[80], key[48];
    snprintf(b, sizeof b, "%02d%02d %s", (int)(t / 3600000), (int)(t / 60000 % 60), line);
    if (ism_line_key(line, key, sizeof key)) ui_decode_line_replace(key, b);   /* one line per sensor or remote key */
    else ui_decode_line(b);
    rtt_printf("ISM %s\n", line);
}

static void dfh_ism(void *p, uint32_t n) { (void)n; on_ism(p, NULL); }
static void dfr_ism(const char *line, void *u)
{
    if (in_stream()) dfr_put(dfh_ism, line, (uint32_t)strlen(line) + 1u, NULL, 0); else on_ism(line, u);
}

static bool ism_start(void)
{
    sonde_stop();
    mesh_stop();
    s_ism = ism_rx_create((float)SONDE_IQ_FS_OUT, dfr_ism, NULL);
    if (!s_ism) return false;
    if (s_set.ism_bw == 0) {
        if (!siq_start(false)) { sonde_stop(); return false; }
    } else {
        s_wiq_ring = malloc(WIQ_RING * sizeof *s_wiq_ring);
        if (!s_wiq_ring) { sonde_stop(); return false; }
        ism_rx_set_bandwidth(s_ism, s_set.ism_bw == 1 ? 20000.0f : 40000.0f);
        NVIC_DisableIRQ(DMA2_Stream5_IRQn);
        wide_iq_attach(&s_wiq, s_wiq_ring, WIQ_RING);
        wide_iq_flush(&s_wiq);
        wide_iq_enable(&s_wiq, 1);
        NVIC_EnableIRQ(DMA2_Stream5_IRQn);
        siq_set_shifts();
    }
    rtt_printf("ism: OOK on the dial, channel +-%d kHz\n", 10 << s_set.ism_bw);
    return true;
}

/* The RTC's rate against the TCXO, measured while the radio runs (app/rtc_drift.c): each
 * 2 h window that finds it more than 0.7 ppm out trims RTC_CALR by that much (the register
 * steps by 0.95 ppm) and keeps the trim in the settings. Not when the CPU runs from HSI. */
static rtc_drift_t s_rdrift;
static void rtc_drift_work(uint32_t now)
{
    static uint32_t last;
    if (now - last < 60000u) return;
    last = now;
    int64_t r;
    if ((clock_failures() & (CLOCK_FAIL_HSE | CLOCK_FAIL_PLL | CLOCK_FAIL_PLL_HSI)) || !rtc_read_ms(&r)) { rtc_drift_restart(&s_rdrift); return; }
    double ppm;
    if (!rtc_drift_feed(&s_rdrift, now, r, rtc_steps_ms(), &ppm)) return;
    const float trim = rtc_trim_ppm();
    rtt_printf("RTC: %+.2f ppm against the TCXO over the last 2 h (trim %+.1f ppm)\n", ppm, (double)trim);
    if (ppm < 0.7 && ppm > -0.7) return;
    if (rtc_set_trim_ppm(trim - (float)ppm)) {
        s_set.rtc_trim_dppm = (int16_t)lrintf(rtc_trim_ppm() * 10.0f);
        rtc_drift_restart(&s_rdrift);
        rtt_printf("RTC: trim now %+.1f ppm\n", (double)rtc_trim_ppm());
    }
}

/* WWV/WWVH: a verified frame gives our clock's error. Take off the radio path (to the
 * nearer station when the locator is set: 3.34 ms per 1000 km, a skywave path a few per
 * cent longer than the great circle), then step the clock (an error of 1 s or more, or a
 * clock never set) or slew it, and put the time in the RTC. */
static void on_wwv_time(const wwv_time_t *t, void *u)
{
    (void)u;
    double delay = 0, hl, ho;
    if (s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho)) {
        double a = geo_look(hl, ho, 0, 40.68, -105.04, 0).dist_km;     /* WWV, Fort Collins */
        double b = geo_look(hl, ho, 0, 21.99, -159.76, 0).dist_km;     /* WWVH, Kauai */
        delay = (a < b ? a : b) * 1.04 / 299.792;
    }
    const int64_t off = t->offset_ms - (int64_t)llround(delay);
    const int64_t truth = utc_now_ms() - off;            /* the right time now */
    char line[64];
    if (!s_clock_set || off >= 1000 || off <= -1000) {
        utc_set_ms(utc_now_ms() - off);
        iq_lock(); if (s_wwv) wwv_rx_clock_stepped(s_wwv); iq_unlock();   /* the stream task runs it */
        snprintf(line, sizeof line, "clock set from WWV (was %+lld ms off)", (long long)off);
    } else if (off > 20 || off < -20) {
        utc_slew_ms((int32_t)-off);
        snprintf(line, sizeof line, "clock corrected by %+lld ms (WWV)", (long long)-off);
    } else snprintf(line, sizeof line, "clock right to %lld ms (WWV)", (long long)off);
    const bool rtc = rtc_write_ms(truth);
    s_clock_set = true; s_clock_doubt = false;
    ui_decode_line(line);
    rtt_printf("%s, path delay %.0f ms%s\n", line, delay, rtc ? ", RTC updated" : "");
}

static void on_wwv_text(const char *line, const char *key, void *u)
{
    (void)u;
    if (key) ui_decode_line_replace(key, line); else ui_decode_line(line);
}

DFR_STRUCT(wwv_time, wwv_time_t)
/* WWV text: the line, then the key (when there is one), each with its 0 */
static void dfh_wwv_text(void *p, uint32_t n)
{
    const char *line = p; const size_t l = strlen(line) + 1u;
    on_wwv_text(line, n > l ? line + l : NULL, NULL);
}
static void dfr_wwv_text(const char *line, const char *key, void *u)
{
    if (!in_stream()) { on_wwv_text(line, key, u); return; }
    dfr_put(dfh_wwv_text, line, (uint32_t)strlen(line) + 1u, key, key ? (uint32_t)strlen(key) + 1u : 0u);
}

static bool wwv_start(void)
{
    sonde_stop();
    s_wwv = malloc(sizeof *s_wwv);
    if (!s_wwv) return false;
    wwv_rx_init(s_wwv, dfr_wwv_time, dfr_wwv_text, NULL);
    if (!siq_start(false)) { sonde_stop(); return false; }
    return true;
}

/* the info strip: searching, seconds locked, time decoded */
static void wwv_work(void)
{
    if (!s_wwv) return;
    static const char *const ST[3] = { "search", "seconds", "time ok" };
    const char *t = ST[wwv_rx_state(s_wwv)];
    if (strcmp(t, s_st.dec_info)) snprintf(s_st.dec_info, sizeof s_st.dec_info, "%s", t);
}

DFR_STRUCT(pocsag, pocsag_msg_t)

static bool pocsag_start(void)
{
    sonde_stop();
    s_pocsag = pocsag_rx_create((float)SONDE_IQ_FS_OUT, dfr_pocsag, NULL);
    if (!s_pocsag || !siq_start(false)) { sonde_stop(); return false; }
    return true;
}

/* RDS clock time (group 4A): an FM station sends UTC at the start of each minute (bench 2026-12-23,
 * Melbourne: Triple M does, triple j, Nova and ABC Classic do not).
 * - Clock not set (no RTC time, no make settime, no Set clock): set it, date and time, to about
 *   0.1 s without a PC, close enough for FT8 to take over.
 * - Clock set but dated before 2024: Set clock sets only the time of day (make settime did too
 *   until it sent the day), so the RTC's date may never have been set (bench: 2001-01-11). Take the date from RDS and keep our
 *   time of day, which FT8 or the PC made more accurate than a broadcaster's.
 * - Otherwise leave it (some stations' clocks are off by seconds or minutes); a difference over
 *   2 s is logged once per station.
 * Polled every main-loop pass, so the age of a new 4A group is the group itself (88 ms) plus the
 * audio path. (From GALENA SDR by Selenium2106.) */
#define RDS_CT_LATENCY_MS 100
static void rds_clock_poll(void)
{
    static uint32_t seen; static uint16_t warned_pi;
    if (s_set.mode != DM_WFM) return;
    const rds_t *r = rx_rds(&s_rx);
    if (!r->ct_valid) { seen = r->ct_seq; return; }
    if (r->ct_seq == seen) return;
    seen = r->ct_seq;
    if (r->ct_mjd < 60310 || r->ct_mjd > 80000) return;           /* before 2024 or far ahead: a bad clock */
    const int64_t t = rds_ct_utc_ms(r->ct_mjd, r->ct_h, r->ct_m) + RDS_CT_LATENCY_MS;
    const int64_t now = utc_now_ms(), d = now - t, DAY = 86400000;
    if (!s_clock_set) {
        utc_set_ms(t); s_clock_set = true;
        const bool rtc = rtc_write_ms(t);
        rtt_printf("clock set from RDS clock time (PI %04X)%s\n", (unsigned)r->pi, rtc ? ", RTC updated" : "");
        ui_decode_line("Clock set from the FM station's RDS time");
    } else if (now < 1704067200000LL) {                             /* before 2024-01-01: no date was ever set */
        int64_t t2 = t - t % DAY + now % DAY;                       /* RDS date, our time of day */
        if (t2 - t > DAY / 2) t2 -= DAY;
        if (t - t2 > DAY / 2) t2 += DAY;                            /* across midnight: the nearer day */
        utc_set_ms(t2);
        const bool rtc = rtc_write_ms(t2);
        rtt_printf("date set from RDS clock time (PI %04X), time of day kept%s\n", (unsigned)r->pi, rtc ? ", RTC updated" : "");
        ui_decode_line("Date set from the FM station's RDS time");
    } else if ((d > 2000 || d < -2000) && r->pi != warned_pi) {
        warned_pi = (uint16_t)r->pi;
        rtt_printf("RDS clock time (PI %04X): our clock is %+ld s from it; left as it is\n", (unsigned)r->pi,
                   (long)(d / 1000));                               /* newlib-nano printf: no %lld */
    }
}

/* FT8/FT4/WSPR decode only within about 2 s (FT4: 1 s) of the right time */
/* A decoder could not get its memory: say so in the log and on the decode lines (it was only in
 * the log, and FT8 with USB audio on looked as if it ran: radio, 2026-12-28). */
static void dec_failed(const char *name)
{
    char b[64];
    rtt_printf("decoder: %s start failed (heap)\n", name);
    snprintf(b, sizeof b, "%s cannot start: not enough memory", name);
    ui_decode_line(b);
    if (g_usb_audio) ui_decode_line("USB audio holds 22 KB: off in MENU > System");
}

static void clock_warning(int dec)
{
    if (!(dec == DEC_FT8 || dec == DEC_FT4 || dec == DEC_WSPR || dec == DEC_NCDXF)) return;
    if (s_clock_set && s_clock_doubt) {                /* the battery was out: the RTC may have stopped */
        ui_decode_line("Clock may be off (power was lost): sync it");
        ui_decode_line("Web page: Sync time; USB: make settime");
        rtt_printf("decoder: the clock came from the RTC after a loss of supply and may be off; sync it\n");
        return;
    }
    if (s_clock_set) return;
    ui_decode_line("Clock not set: no decodes until it is right");
    ui_decode_line("Set it: make settime (USB) or HARD > Set Clock");
    rtt_printf("decoder: the clock is not set; FT8/FT4/WSPR need UTC to within ~1-2 s (make settime)\n");
}

static void dec_quiesce(void);                       /* the decode task (below) lets go */
static uint32_t dec_clock(void);
static bool wspr_abort_check(void);

/* samples the decoders never saw because the main loop fell behind a ring (the 5 s log) */
static uint32_t s_dring_lost;
/* a new decoder: what its ring drops while the decoder is made, the mode changes and the new
 * screen is first drawn is not counted: 12,000-14,000 samples at 160 kHz before this, 2,048 (13 ms)
 * with the clear after apply_settings (2026-12-28), once. Losses count from 1 s after the start. */
static uint32_t s_ring_from;
static void ring_loss_clear(void)
{
    s_ring_from = board_millis() + 1000u;
    s_dring_lost = 0;
    if (s_siq_ring) (void)sonde_iq_take_overruns(&s_siq);
    if (s_siq2_ring) (void)sonde_iq_take_overruns(&s_siq2);
    if (s_wiq_ring) (void)wide_iq_take_overruns(&s_wiq);
}

static void start_decoder(int dec)
{
    ui_geo_clear();                                  /* a balloon's QR code belongs to its decoder */
    dec_quiesce();                                   /* the decode task lets go of the FT8/WSPR buffers */
    iq_lock();                                       /* ... and the stream task of the I/Q decoders' */
    dfr_free();                                      /* their last results first (on_ais needs its names) */
    ftx_rx_stop();
    wspr_rx_stop();
    sonde_stop();
    horus_stop();
    sstv_stop();
    wefax_stop();
    aprs_stop();
    mesh_stop();
    deepcw_stop();
    rttynn_stop();
    free(s_rtty); s_rtty = NULL;
    free(s_ncdxf); s_ncdxf = NULL;
    dec_scratch_clear();                             /* FT8/FT4 and WSPR share it: all stopped above */
    heap_trim();                                     /* a freed top (monitor, scan, wide view) back to the unclaimed space */
    ui_spot_store(false);                            /* the map's spots: opened after the decoder, below */
    s_st.decoder_busy = false;
    s_st.dec_info[0] = 0;
    {   /* FT8/FT4 time budget (soft: no new pass or AP try after it). 1.8 s found no more decodes than
         * 1.5 s on 40 m (60 + 60 slots, 2026-12-28), so 1.5 s keeps the panorama's pause short. The
         * deadline is the hard stop: the stream task holds the next slot's audio in a 2.05 s ring while
         * a decode runs, from the slot's start, about 1 s after the decode began (14.0 s of 15; FT4 6.3
         * of 7.5), so 1.85 s leaves over 1 s of margin. With the soft budget alone, decodes timed by
         * the ui task took up to 2.05 s; none reached the deadline in 480 slots */
        ftx_rx_opts_t o; ftx_rx_default_opts(&o);
        o.clock_ms = dec_clock;
        o.budget_ms = dec == DEC_FT4 ? 900u : 1500u;
        o.deadline_ms = 1850u;
        ftx_rx_set_opts(&o);
        ftx_rx_set_mycall(s_set.mycall);
    }
    ui_clear_decodes();
    clock_warning(dec);
#if COOEE_NN
    if (dec == DEC_CW && s_set.cw_deep) {
        if (!deepcw_start()) dec_failed("CW-DEEP");
    } else
#endif
    if (dec == DEC_CW) {
        cw_rx_cfg_t c; cw_rx_default_cfg(&c);
        c.sample_rate = RX_FS_OUT;
        int m = s_set.mode;
        c.pitch_hz = (m == DM_CW || m == DM_USB || m == DM_LSB) ? 0.5f * (s_set.bw_lo[m] + s_set.bw_hi[m]) : 700.0f;
        if (m != DM_CW) c.auto_pitch = true;            /* SSB passband: find the tone */
        cw_rx_init(&s_cw, &c, dfr_text, NULL);
    } else if (dec == DEC_WSPR) {
        /* WSPR: dial 1.5 kHz below the band's WSPR window (e.g. 14.0956 USB), audio 1400-1600 Hz */
        if (!wspr_rx_start(RX_FS_OUT, 1500.0f)) dec_failed("WSPR");
        wspr_rx_cfg()->abort = wspr_abort_check;
    } else if (dec == DEC_RTTY) {
        /* the last entry of each is Auto (0: found from the signal) */
        static const float BAUD[] = { 45.45f, 50.0f, 75.0f, 0 }, SHIFT[] = { 85, 170, 425, 450, 850, 0 };
        rtty_auto_cfg_t c; rtty_auto_default_cfg(&c);
        c.sample_rate = RX_FS_OUT;
        c.baud = BAUD[s_set.rtty_baud_i]; c.shift_hz = SHIFT[s_set.rtty_shift_i];
        /* the tone search covers the passband (SSB modes) */
        int m = s_set.mode;
        if (m == DM_USB || m == DM_LSB) {
            float lo = (float)s_set.bw_lo[m], hi = (float)s_set.bw_hi[m];
            c.fmin_hz = lo < 100 ? 100 : lo; c.fmax_hz = hi > 3900 ? 3900 : hi;
        }
        /* fixed tones (2210 centre) are for LSB reception; USB inverts mark/space */
        bool usb = m == DM_USB;
        c.reverse = s_set.rtty_rev == 2 ? -1 : (int)(usb ^ (s_set.rtty_rev != 0));
        c.reverse_guess = usb;
        s_rtty = malloc(sizeof *s_rtty);            /* before RTTY-DEEP's block */
        if (s_rtty) rtty_auto_init(s_rtty, &c, dfr_text, NULL);
        else dec_failed("RTTY");
        s_rtty_gen = ~0u;
#if COOEE_NN
        s_rttynn_failed = false;
        if (s_set.rtty_deep && c.baud > 0 && c.shift_hz > 0 && (s_set.rtty_baud_i != 0 || s_set.rtty_shift_i != 1))
            rtt_printf("RTTY-DEEP: 45.45 Bd / 170 Hz only: classic RTTY instead\n");
#endif
    } else if (dec == DEC_NAVTEX) {
        navtex_rx_cfg_t c; navtex_rx_default_cfg(&c);       /* USB, dial 1 kHz below: tones 915 / 1085 Hz */
        c.sample_rate = RX_FS_OUT;
        navtex_rx_init(&s_navtex, &c, dfr_text, NULL);
    } else if (dec == DEC_NCDXF) {
        s_ncdxf = malloc(sizeof *s_ncdxf);
        if (s_ncdxf) ncdxf_rx_init(s_ncdxf, RX_FS_OUT, dfr_ncdxf, NULL);
        else dec_failed("NCDXF");
    }
    if (dec == DEC_FT8 || dec == DEC_FT4) {
        const ftx_rx_proto_t p = dec == DEC_FT8 ? FTX_RX_FT8 : FTX_RX_FT4;
        bool ok = ftx_rx_start(p, RX_FS_OUT, 200.0f, 3000.0f);
        if (!ok && s_hn) { hn_give_up("FT8/FT4 needs the heap"); ok = ftx_rx_start(p, RX_FS_OUT, 200.0f, 3000.0f); }
        if (!ok) dec_failed(dec == DEC_FT8 ? "FT8" : "FT4");
    }
    if (dec == DEC_HORUS && !horus_start()) dec_failed("HORUS");
    if (dec == DEC_SONDE && !sonde_start()) dec_failed("SONDE");
    if (dec == DEC_MESH && !mesh_start()) dec_failed("MESH");
    if (dec == DEC_AIS && !ais_start()) dec_failed("AIS");
    if (dec == DEC_APRS && !aprs_start()) dec_failed("APRS");
    if (dec == DEC_SSTV && !sstv_start()) dec_failed("SSTV");
    if (dec == DEC_POCSAG && !pocsag_start()) dec_failed("POCSAG");
    if (dec == DEC_WWV && !wwv_start()) dec_failed("WWV");
    if (dec == DEC_WEFAX && !wefax_start()) dec_failed("WEFAX");
    if (dec == DEC_M17 && !m17_start()) dec_failed("M17");
    if (dec == DEC_ISM && !ism_start()) dec_failed("ISM");
    /* every decoder but FT8/FT4/WSPR (their results come through s_decq) sends results this way */
    if (dec != DEC_OFF && dec != DEC_FT8 && dec != DEC_FT4 && dec != DEC_WSPR) dfr_alloc();
    /* The map's spot store (heap, only while a spot decoder runs) after the decoder: FT8 needs about
     * 328 KB in one piece, and with USB audio on (22 KB) the store's 17 KB taken first left it short
     * (radio, 2026-12-28: 324,168 B free in one piece). The store takes what is left (wm_open). */
    ui_spot_store(dec == DEC_FT8 || dec == DEC_FT4 || dec == DEC_WSPR || dec == DEC_NCDXF);
    s_strm_dec = dec;
    ring_loss_clear();
    iq_unlock();
    rtt_printf("decoder: %s\n", dec == DEC_OFF ? "off" : dec == DEC_FT8 ? "FT8" : dec == DEC_FT4 ? "FT4" :
               dec == DEC_CW ? (s_set.cw_deep ? "CW-DEEP (DeepCW neural model; text a word at a time, ~2 s behind)" : "CW") : dec == DEC_RTTY ? (NN_ON(s_rttynn) ? "RTTY-DEEP (neural model; text a few characters at a time, 2-6 s behind)" : "RTTY") : dec == DEC_SONDE ? (s_set.sonde_type == SONDE_IMET4 ? "SONDE iMet-4 (AFSK 1200, 400-406 MHz, NFM to listen)" :
                                                    s_set.sonde_type == SONDE_C50 ? "SONDE SRS-C50 (AFSK 2400, NFM to listen)" :
                                                    "SONDE RS41 (400-406 MHz, NFM to listen)") :
               dec == DEC_HORUS ? "HORUS" : dec == DEC_POCSAG ? "POCSAG (512/1200/2400 Bd, NFM to listen)" :
               dec == DEC_APRS ? "APRS (AFSK 1200, NFM)" : dec == DEC_AIS ? "AIS (both channels)" :
               dec == DEC_MESH ? "MESH (Meshtastic LongFast, receive only)" : dec == DEC_SSTV ? "SSTV (USB on HF, NFM for the ISS; tap the picture for full size)" :
               dec == DEC_WSPR ? "WSPR (2-minute slots, even minutes)" :
               dec == DEC_NAVTEX ? "NAVTEX (SITOR-B, USB with the dial 1 kHz below; BAND page 4)" :
               dec == DEC_WEFAX ? "WEFAX (120 lpm, IOC 576, USB with the dial 1.9 kHz below; BAND page 5)" :
               dec == DEC_M17 ? "M17 (4FSK 4800 Bd on the dial; voice, callsigns, text, packets)" :
               dec == DEC_NCDXF ? "NCDXF beacons (CW, dial 650 Hz below 14.100 18.110 21.150 24.930 28.200; needs the clock)" :
               dec == DEC_WWV ? "WWV/WWVH time code (AM on 2.5/5/10/15/20/25 MHz; sets the clock)" :
               dec == DEC_ISM ? "ISM (OOK 433.92 MHz: Nexus, Prologue, Acurite 609, Oregon v2.1, WH2, EV1527, other pulse trains analysed; AM to listen)" : "(not available yet)");
}

#define CH(f) (!s_hw_valid || memcmp(&s_set.f, &s_hw.f, sizeof s_set.f) != 0)
/* Picking a decoder (not at boot) moves to where it listens: app/band_plan.c */
static void decoder_preset(int dec)
{
    uint32_t hz; uint8_t mode = s_set.mode;
    bool moved = band_plan_preset(dec, s_set.freq_hz, &hz, &mode);
    const band_t *b = band_of(hz);
    if (moved || mode != s_set.mode)
        rtt_printf("decoder preset: %lu Hz %s%s%s\n", (unsigned long)hz, ui_mode_name(mode),
                   b ? ", " : "", b ? b->name : "");
    s_set.freq_hz = hz; s_set.mode = mode;
}

static void apply_settings(void)
{
    settings_m17_rule(&s_set, s_hw_valid ? &s_hw : NULL);   /* M17 = NFM + its receiver (the MODE tile) */
    settings_sanitize(&s_set);
    if (CH(rf_gain)) {                    /* AGC starts from the manual gain it replaces */
        s_backoff_db = 0;
        if (rf_agc_on()) rf_agc_init(&s_rfagc, s_hw_valid && s_hw.rf_gain < RF_GAIN_AGC ? s_hw.rf_gain : 40);
    }
    if (s_hw_valid && CH(decoder)) decoder_preset(s_set.decoder);
    if (s_hw_valid && CH(decoder)) s_set.scope_flip = 0;   /* a new decoder starts on its own scope */
    const bool demod = settings_demod_changed(&s_set, s_hw_valid ? &s_hw : NULL);   /* the retune redraws the shading */
    bool tune_needed = CH(decoder) || CH(scope_flip) || CH(freq_hz) || CH(rf_gain) || CH(lna_gr) || CH(mix_gr) || CH(fcorr_hz) || CH(zoom) || demod;
    if (demod) {
        set_demod(s_set.mode, s_set.bw_lo[s_set.mode], s_set.bw_hi[s_set.mode]);
        if (s_hw_valid && (CH(mode) || CH(sam_sb)))
            rtt_printf("mode %s\n", s_set.mode == DM_SAM ? ui_sam_name(s_set.sam_sb) : ui_mode_name(s_set.mode));
    }
    /* Auto level: after a band, zoom or gain change the scale follows the new floor at once
     * for AU_SETTLE rows, while the averaged spectrum settles (a change under AU_JUMP was
     * otherwise followed at 10 % a row: a band of bright waterfall rows). A retune: once the dial
     * rests off the span the scale was set on (spec_auto_tuned); not while the knob turns. */
    if (s_hw_valid && CH(freq_hz))
        spec_auto_tuned(&s_spec, s_set.freq_hz, (uint32_t)(s_st.hz_per_col * (float)SPEC_W));
    if (s_hw_valid && (CH(zoom) || CH(att_db) || CH(preamp) || CH(rf_gain) || CH(lna_gr) || CH(mix_gr) || CH(ant_hiz) ||
                       CH(decoder) || CH(mode) || CH(pga_boost_off)))
        spec_auto_settle(&s_spec);
    if (tune_needed) retune();
    if (CH(att_db)) fe_set_attenuator_db(s_set.att_db);
    if (CH(preamp)) fe_preamp(s_set.preamp);
    if (CH(pga_boost_off)) codec_set_pga_boost(!s_set.pga_boost_off);   /* at boot too: s_hw_valid is false */
    fe_set_antenna(s_set.ant_hiz, s_set.freq_hz);      /* HF board relay: pulses on change only (stock 0x0800e746) */
    if (CH(volume)) codec_set_volume(s_set.volume);
    if (CH(out)) codec_set_output((codec_out_t)s_set.out);
    if (CH(fft_ave)) s_spec.avg_k = 1.0f / (1.0f + s_set.fft_ave);
    if (CH(fft_scale) || CH(wtf_auto_off)) spec_scale();
    if (CH(wtf_auto_off)) s_spec.auto_on = !s_set.wtf_auto_off;
    if (CH(spec_sharp)) s_spec.sharp = s_set.spec_sharp;
    if (CH(fft_color)) s_spec.pal_id = s_set.fft_color;
    if (CH(wtf_gain)) s_spec.wf_gain_db = (s_set.wtf_gain - 50) * 0.4f;
    if (CH(wtf_gamma)) spec_set_wf_gamma(&s_spec, (float)s_set.wtf_gamma / 10.0f);
    if (CH(mycall)) { dec_quiesce(); ftx_rx_set_mycall(s_set.mycall); }
    if (CH(zoom) && !zoom_wide(s_set.zoom) && s_scan.st == UI_SCAN_OFF) wide_mem(false);   /* before a decoder starts again; a scan keeps them */
    if (CH(decoder) || (s_set.decoder == DEC_SONDE && CH(sonde_type)) || (s_set.decoder == DEC_ISM && CH(ism_bw)) || (s_set.decoder == DEC_CW && CH(cw_deep)) || (s_set.decoder == DEC_RTTY && CH(rtty_deep)) || ((s_set.decoder == DEC_CW || s_set.decoder == DEC_RTTY) &&
                        (CH(mode) || CH(bw_lo) || CH(bw_hi) || CH(rtty_baud_i) || CH(rtty_shift_i) || CH(rtty_rev))))
        start_decoder(dec_run());
    else if (CH(zoom) && (zoom_wide(s_set.zoom) || zoom_wide(s_hw.zoom))) start_decoder(dec_run());   /* wide on / off */
    if (CH(zoom) && zoom_wide(s_set.zoom)) wide_mem(true);   /* after the decoder has stopped */
    if (CH(zoom)) { pan_lock(); spec_fft_dc_relearn(); pan_unlock(); }
    if (CH(wfm_stereo)) rx_locked(rx_set_stereo, s_set.wfm_stereo);
    if (CH(notch_on) || CH(notch_hz)) {
        NVIC_DisableIRQ(DMA2_Stream5_IRQn);
        rx_set_notch(&s_rx, s_set.notch_on, (float)s_set.notch_hz, 80.0f);
        NVIC_EnableIRQ(DMA2_Stream5_IRQn);
    }
    if (CH(nr_on) || CH(nr_thresh) || CH(nr_type) || CH(anf_mode) || CH(man_gain) || CH(voice_comp) || CH(agc_mode) || CH(agc_lim) || CH(agc_gain) || CH(eq_type) || CH(sql_on) ||
        CH(sql_thresh) || CH(asql_on) || CH(nb_on) || CH(nb_thresh) || CH(nb_config) || CH(mode) || CH(bw_lo) || CH(bw_hi) ||
        CH(rf_gain) || CH(lna_gr) || CH(mix_gr) || CH(preamp) || CH(pga_boost_off))
        apply_audio();
    else if (CH(freq_hz) && (lna_on(&s_set, s_set.freq_hz) != lna_on(&s_hw, s_hw.freq_hz) ||
             (lna_on(&s_set, s_set.freq_hz) && lna_gr_db(s_set.freq_hz) != lna_gr_db(s_hw.freq_hz))))
        apply_audio();                                /* squelch threshold follows the S-meter band */
    if (s_hw_valid && CH(usb_audio)) rtt_printf("USB audio %s: takes effect at the next power-on\n", s_set.usb_audio ? "on" : "off");
    if (CH(enc1_rev) || CH(enc2_rev)) { g_enc_tune.reverse = s_set.enc1_rev; g_enc_vol.reverse = s_set.enc2_rev; }
    if (CH(enc_full)) {                               /* both knobs: one board, one encoder type */
        const int32_t n = s_set.enc_full ? 4 : 2;
        __disable_irq(); enc_set_per_detent(&g_enc_tune, n); enc_set_per_detent(&g_enc_vol, n); __enable_irq();
    }
    if (CH(decoder)) ring_loss_clear();               /* the mode change after it (apply_audio, ~90 ms for ISM's AM) */
    if (s_hw_valid && memcmp(&s_set, &s_hw, sizeof s_set) != 0) s_changed_at = board_millis() | 1u;
    s_hw = s_set;
    s_hw_valid = true;
    static const int TSM[DM_COUNT] = { 5, 1, 2, 4, 4, 3, 5 };   /* TS-480 mode digits */
    usb_cat_publish(s_set.freq_hz, TSM[s_set.mode], 0, s_set.volume * 4);
}

static bool fram_rd(uint16_t a, void *d, uint32_t n) { return fram_read(a, d, n); }
static bool fram_wr(uint16_t a, const void *s, uint32_t n) { return fram_write(a, s, n); }

static void save_settings(const char *why)
{
    if (!s_save_ok) { rtt_printf("settings: not saved (FRAM area not ours or no FRAM)\n"); return; }
    bool ok = settings_save(&s_set, fram_wr, fram_rd);
    if (ok) { s_saved = s_set; s_st.saved_flash_ms = board_millis() + 1500u; }
    rtt_printf("settings: %s (%s)\n", ok ? "saved" : "SAVE FAILED", why);
}

/* FT8/FT4 time sync is locked and has nothing left to slew: the UTC clock is right
 * to a few tens of ms. Put it in the RTC (at most every 10 min, and only when the
 * RTC is more than 50 ms off), so that the next boot starts on time and the RTC's
 * drift does not build up between `make settime`s. */
static void rtc_from_timesync(void)
{
    const uint32_t now = board_millis();
    if (utc_slew_pending() == 0) s_clock_doubt = false;   /* locked and settled: the decodes vouch for the clock */
    if (!rtc_ok() || utc_slew_pending() != 0) return;
    if (s_rtc_synced_at && now - s_rtc_synced_at < 10u * 60u * 1000u) return;
    s_rtc_synced_at = now ? now : 1u;
    const int64_t DAY = 86400000;
    int64_t r, u = utc_now_ms();
    long off = 0;
    const bool have = rtc_read_ms(&r);
    if (have) {                                /* time of day only: the date may be a stand-in */
        int64_t dd = ((u - r) % DAY + DAY) % DAY;
        off = (long)(dd > DAY / 2 ? dd - DAY : dd);
        if (off >= -50 && off <= 50) return;
    }
    if (rtc_write_ms(utc_now_ms())) {
        s_clock_set = true;
        if (have) rtt_printf("RTC corrected by %+ld ms from the FT8 time sync\n", off);
        else rtt_printf("RTC set from the FT8 time sync\n");
    }
}

static void on_decode(const ftx_decode_t *d, void *u)
{
    (void)u;
    int64_t t = d->slot_start_ms / 1000;
    int hh = (int)((t / 3600) % 24), mm = (int)((t / 60) % 60), ss = (int)(t % 60);
    char line[80];
    snprintf(line, sizeof line, "%02d%02d%02d %+3d %+4.1f %4.0f ~ %s", hh, mm, ss, (int)lroundf(d->snr_db), d->dt_s, d->freq_hz, d->text);
    rtt_printf("%s\n", line);
    ui_decode_line(line);
    ui_ft8_spot(d->text, d->snr_db, d->slot_start_ms);
    ts_add_dt(d->dt_s);
}

/* ---- the decode task (FreeRTOS port, phase 3) ----
 * FT8/FT4 and WSPR slot decodes (0.5-4 s) run here, below the main loop, so the screen, knobs,
 * touch and console keep going meanwhile. While a decode is pending, ftx_rx_push and
 * wspr_rx_push (main loop) only run the input filters: the buffers the decode reads are not
 * written until it clears its pending flag. The decode task never touches the UI: each result
 * goes through s_decq to the main loop, which logs and draws it and finishes the slot. A decoder
 * is stopped or changed only after dec_quiesce(). */
enum { DQ_FTX, DQ_WSPR, DQ_FTX_DONE, DQ_WSPR_DONE };   /* queue message kinds */
enum { JOB_IDLE = 0, JOB_FTX, JOB_WSPR };              /* s_dec_job: never 0 while a decode runs */
typedef struct {
    uint8_t kind;
    int16_t k;                       /* DONE: decodes */
    uint32_t ms;                     /* DONE: decode time */
    union { ftx_decode_t f; wspr_decode_t w; } u;
} decq_msg_t;
#define DECQ_N 8                     /* the decode task waits when it is full (the main loop drains every ms) */
static StaticQueue_t s_decq_q;
__attribute__((section(".itcm_bss"))) static uint8_t s_decq_buf[DECQ_N * sizeof(decq_msg_t)];
static QueueHandle_t s_decq;
static StaticTask_t s_dect_tcb;
static StackType_t s_dect_stack[8192 / sizeof(StackType_t)];   /* FT8 needs 6.6 KB (-fcallgraph-info=su), WSPR 4.6 KB */
static TaskHandle_t s_dect;
static StaticTask_t s_strm_tcb;
static void stream_task(void *arg);
/* the screen mirror waits up to 50 ms a frame for USB room (ui/mirror.c): sleep meanwhile, so the
 * lower tasks run, instead of spinning (the usb task, above the main loop, empties the ring) */
static void mirror_wait_idle(void) { if (rtos_up()) vTaskDelay(1); }
/* the stream task's stack, in ITCM (CPU only; no decoder puts a DMA buffer on its stack). The deepest
 * decoder path is 1,232 B by -fcallgraph-info=su (ISM; RS41 1,172 B), but 1,728 B was measured on the
 * radio (2026-12-28: interrupt frames on the task's stack, calls through pointers): 3 KB */
__attribute__((section(".itcm_bss"))) static StackType_t s_strm_stack[3072 / sizeof(StackType_t)];
static volatile uint8_t s_dec_job;   /* JOB_IDLE, or JOB_FTX / JOB_WSPR while a decode runs */
static volatile bool s_dec_abort;
static volatile float s_dec_min_snr;

static void decq_ftx(const ftx_decode_t *d, void *u)
{
    (void)u;
    decq_msg_t m = { .kind = DQ_FTX };
    m.u.f = *d;
    xQueueSend(s_decq, &m, portMAX_DELAY);
}
static void decq_wspr(const wspr_decode_t *d, void *u)
{
    (void)u;
    decq_msg_t m = { .kind = DQ_WSPR };
    m.u.w = *d;
    xQueueSend(s_decq, &m, portMAX_DELAY);
}
/* the FT8/FT4 budget clock: an abort jumps it far ahead, so the decoder stops at its next check */
static uint32_t dec_clock(void) { return board_millis() + (s_dec_abort ? 0x40000000u : 0u); }
/* WSPR stops at its next check (at most ~5 ms of Fano work), so a decoder change during a WSPR decode
 * no longer holds the screen for up to 3 s */
static bool wspr_abort_check(void) { return s_dec_abort; }

static void dec_task(void *arg)
{
    (void)arg;
    for (;;) {
        rtos_wd_arm(false);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        rtos_wd_arm(true);
        const uint8_t job = s_dec_job;
        const uint32_t c0 = board_millis();
        decq_msg_t m = { .kind = job == JOB_WSPR ? DQ_WSPR_DONE : DQ_FTX_DONE };
        m.k = (int16_t)(job == JOB_WSPR ? wspr_rx_decode(decq_wspr, NULL, s_dec_min_snr)
                                        : ftx_rx_decode(decq_ftx, NULL, s_dec_min_snr));
        m.ms = board_millis() - c0;
        xQueueSend(s_decq, &m, portMAX_DELAY);
        s_dec_job = JOB_IDLE;
    }
}

static void dec_start(uint8_t job)
{
    s_dec_min_snr = (float)s_set.min_snr;
    s_dec_job = job;
    s_st.decoder_busy = true;
    xTaskNotifyGive(s_dect);
}

/* ---- the pan task: the panorama's FFTs (FreeRTOS port phase 6) ----
 * The ui task posts one job at a time (about 10 a second) with the settings it needs; the pan task
 * turns the I/Q snapshot, the 32 kHz tap, the audio ring or a finished wide sweep into raw columns in
 * s_pan_cols. The ui task then scales them (gain, audio floor), pushes the waterfall row and takes the
 * SNR, since s_spec and the gains are its own. Below the ui task, so a slow FFT never holds up input. */
enum { PAN_RF, PAN_NARROW, PAN_AUDIO, PAN_WIDE, PAN_SCAN };
typedef struct { uint8_t kind, zoom; bool dc_reject; int iq_swap, q_invert; float off_hz; uint32_t centre_hz; float hpc; uint32_t lo_hz; } pan_job_t;
static pan_job_t s_pan_job;                  /* written by the ui task before it wakes the pan task */
static volatile bool s_pan_busy;             /* a job posted, its result not yet taken (ui task) */
static volatile bool s_pan_done;             /* the pan task: s_pan_cols holds the job's columns */
__attribute__((section(".d2_ram"))) static float s_pan_cols[SPEC_COLS];   /* 1.25 KB; DTCM is full (CPU only, so D2 is fine) */
__attribute__((section(".d2_ram"))) static int8_t s_pan_pos[SPEC_COLS];   /* PAN_RF: each column's peak bin, for the signal monitor */
__attribute__((section(".itcm_bss"))) static StackType_t s_pant_stack[2560 / sizeof(StackType_t)];   /* 536 B by analysis; 1,308 B measured */
__attribute__((section(".itcm_bss"))) static StaticTask_t s_pant_tcb;   /* DTCM is full */
static TaskHandle_t s_pant;

static void pan_task(void *arg)
{
    (void)arg;
    for (;;) {
        rtos_wd_arm(false);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        pan_lock();                                  /* a bench may hold it for seconds: not supervised yet */
        rtos_wd_arm(true);
        const pan_job_t j = s_pan_job;
        float *const cols = s_pan_cols;
        if (j.kind == PAN_WIDE) {
            spec_fft_dc_reject(j.dc_reject);
            wide_columns(cols);
        } else if (j.kind == PAN_SCAN) {             /* a scan's batch, into s_scan.cols */
            scan_columns(j.dc_reject, j.iq_swap, j.q_invert);
        } else if (j.kind == PAN_AUDIO) {            /* the newest SPEC_AUD_N samples of the decoder ring (it holds 2 s) */
            uint32_t seq, w;
            do { seq = s_dw_seq; w = s_dw; } while (seq != s_dw_seq || (seq & 1u));
            spec_fft_audio_columns(s_dring, DRING, w - SPEC_AUD_N, RX_FS_OUT, cols);
        } else if (j.kind == PAN_NARROW) {           /* 20/10/5 kHz: the newest of the 32 kHz tap */
            iq_lock();                               /* start_decoder may free the tap */
            const uint32_t end = s_siq_ring ? atomic_load_explicit(&s_siq.head, memory_order_acquire) : 0u;
            if (s_siq_ring && end >= (uint32_t)spec_fft_narrow_need(j.zoom))   /* a new ring: enough written */
                spec_fft_columns_narrow((const int16_t *)s_siq_ring, s_siq_n, end, j.zoom, s_siq.out_scale / 32768.0f, cols);
            else for (int i = 0; i < SPEC_COLS; ++i) cols[i] = SPEC_NO_DATA_DB;   /* starting, or no heap for the tap */
            iq_unlock();
        } else {                                     /* the I/Q band: a fresh snapshot from the SAI interrupt */
            s_snap_ready = false; s_snap_req = true;
            if (wait_flag(&s_snap_ready, 200)) {
                spec_fft_dc_reject(j.dc_reject);
                spec_fft_columns(s_snap, j.iq_swap, j.q_invert, j.zoom, j.off_hz, cols);
                spec_fft_peak_pos(j.zoom, j.off_hz, s_pan_pos);   /* ~0.15 ms: carriers to a few Hz for the monitor */
            } else for (int i = 0; i < SPEC_COLS; ++i) cols[i] = SPEC_NO_DATA_DB;
            s_snap_req = false; s_snap_ready = false;
        }
        if (j.kind != PAN_AUDIO && j.kind != PAN_SCAN) spec_fft_blank_below(cols, j.centre_hz, j.hpc, SET_FREQ_MIN_HZ);   /* nothing to see below the floor */
        pan_unlock();
        __atomic_store_n(&s_pan_done, true, __ATOMIC_RELEASE);
    }
}

static void pan_post(uint8_t kind)
{
    s_pan_job = (pan_job_t){ kind, s_set.zoom, !s_set.dc_show, s_rx.iq_swap, s_rx.q_invert, s_spec_off_hz, s_st.centre_hz, s_st.hz_per_col, s_real_lo };
    s_pan_done = false;
    s_pan_busy = true;
    xTaskNotifyGive(s_pant);
}

/* before a decoder stops, starts or changes: wait for the decode task to finish (FT8/FT4 stop at
 * once; a WSPR decode cannot be cut short and runs out, up to about 4 s), dropping its results */
static void dec_quiesce(void)
{
    /* at start-up apply_settings starts the saved decoder before the queue and the scheduler
     * exist: nothing can be decoding then (a queue call here reset the radio at every boot: smoke) */
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return;
    decq_msg_t m;
    if (s_dec_job != JOB_IDLE) {
        const uint8_t job = s_dec_job;
        const uint32_t t0 = board_millis();
        s_dec_abort = true;
        while (s_dec_job != JOB_IDLE) { while (xQueueReceive(s_decq, &m, 0) == pdTRUE) {} wdg_kick(); rtos_sleep_ms(1); }
        s_dec_abort = false;
        rtt_printf("decoder: %s decode stopped for the change (%lu ms)\n", job == JOB_WSPR ? "WSPR" : "FT8/FT4",
                   (unsigned long)(board_millis() - t0));
    }
    while (xQueueReceive(s_decq, &m, 0) == pdTRUE) {}
}

/* MONITOR > SPUR: the list to the FRAM (app/spurs.h). With no band plan record yet the defaults
 * go first, so that firmware without spurs, which wants the whole 1 KB blank or a band plan,
 * still takes the area as ours. */
static void spurs_store(void)
{
    const sigmon_spur_t *s;
    const int n = ui_spurs(&s);
    if (!s_spur_save_ok) { rtt_printf("spurs: %d, not saved (FRAM area not ours or no FRAM)\n", n); return; }
    if (!s_plan_stored && s_plan_save_ok && band_plan_save(fram_wr)) s_plan_stored = true;
    rtt_printf("spurs: %d, %s\n", n, spurs_save(fram_wr, s, n) ? "saved" : "not saved (FRAM error)");
}

static void do_action(ui_action_t a)
{
    switch (a.kind) {
    case UIA_SAVE_MEM: {
        mem_cell_t *c = settings_mem(&s_set, (unsigned)a.arg);
        c->used = 1; c->freq_hz = s_set.freq_hz; c->mode = s_set.mode;
        c->bw_lo = s_set.bw_lo[s_set.mode]; c->bw_hi = s_set.bw_hi[s_set.mode];
        rtt_printf("memory M%ld = %lu Hz %s\n", (long)a.arg + 1, (unsigned long)c->freq_hz, ui_mode_name(c->mode));
        break; }
    case UIA_RECALL_MEM: {
        const mem_cell_t *c = settings_mem(&s_set, (unsigned)a.arg);
        s_set.freq_hz = c->freq_hz; s_set.mode = c->mode;
        if (c->mode == DM_AM) settings_am_recall(&s_set, c->bw_lo, c->bw_hi);   /* AM BC or AM by width */
        else { s_set.bw_lo[c->mode] = c->bw_lo; s_set.bw_hi[c->mode] = c->bw_hi; }
        uint32_t hz; uint8_t mode = s_set.mode;
        if (s_set.decoder != DEC_OFF && band_plan_snap(s_set.decoder, c->freq_hz, &hz, &mode)) {
            s_set.freq_hz = hz; s_set.mode = mode;            /* the decoder's frequency in that band */
            rtt_printf("memory M%ld: %lu Hz -> %lu Hz %s for the decoder\n", (long)a.arg + 1,
                       (unsigned long)c->freq_hz, (unsigned long)hz, ui_mode_name(mode));
        }
        break; }
    case UIA_RESET_SETTINGS:
        settings_defaults(&s_set);
        rtt_printf("settings: reset to defaults (both knobs held)\n");
        ui_full_redraw();
        break;
    case UIA_SET_CLOCK: {
        const int64_t DAY = 86400000;
        int64_t now = utc_now_ms(), t = now - now % DAY + (int64_t)a.arg * 1000;
        utc_set_ms(t); rtc_write_ms(t); s_clock_set = true; s_clock_doubt = false;
        rtt_printf("clock set from HARD > Set Clock\n");
        break; }
    case UIA_SET_GRID: {
        double la, lo;
        if (geo_locator_to_latlon(s_set.qth, &la, &lo))
            rtt_printf("qth %s = %.4f %.4f from HARD > Set Grid\n", s_set.qth, la, lo);
        break; }
    case UIA_CLEAR_DECODES: break;
    case UIA_SAVE_NOW: save_settings("volume knob held"); break;
    case UIA_TOUCH_CAL:
        rtt_printf("touch calibration: x %d/4096 %+d, y %d/4096 %+d\n", s_set.tc_kx, s_set.tc_ox, s_set.tc_ky, s_set.tc_oy);
        save_settings("touch calibration"); break;
    case UIA_SAVE_SPURS: spurs_store(); break;
    default: break;
    }
}

/* SNR: strongest column in the receive passband over the median of the whole panorama */
/* Power-off: AR (end of message, .-.-. as one character) at 20 wpm, 700 Hz, on the speaker,
 * whatever the output setting; at the volume set, but not below 40 (-17 dB) so that it is
 * heard at volume 0. Returns when it has played (~0.84 s). */
#define AR_WPM      20.0f
#define AR_PITCH_HZ 700.0f
#define AR_MIN_VOL  40
static void power_off_ar(void)
{
    /* Issue #27 (OH6UX, confirmed by VK3TR on freertos-port f9c3cc9): a short burst of receiver
     * audio after the AR. The ISR went back to the receiver when the AR ended, and the speaker
     * stayed on until board_power_off, 50 ms later; under FreeRTOS the waits sleep and the ISR runs
     * at the raised volume throughout. Now the output is silent but for the AR from here to the
     * power-off (also the 20 ms while the amplifier wakes), and the speaker goes off when the AR
     * ends. */
    s_off_mute = true;
    codec_set_output(CODEC_OUT_SPK);
    codec_set_volume(s_set.volume > AR_MIN_VOL ? s_set.volume : AR_MIN_VOL);
    board_speaker(true);                              /* also when the screen page muted it */
    board_delay_ms(20);                               /* the amplifier wakes */
    if (!cw_beep_start(&s_beep, ".-.-.", AR_WPM, AR_PITCH_HZ, (float)HAL_SAI_FS_HZ, 8192.0f)) return;   /* -12 dBFS */
    const uint32_t limit = cw_beep_ms(&s_beep, (float)HAL_SAI_FS_HZ) + 300u;
    for (uint32_t t = 0; s_beep.active && t < limit; ++t) board_delay_ms(1);
    s_beep.active = false;
    board_delay_ms(30);                               /* the AR's last blocks leave the DMA buffers (2 x 12.8 ms) */
    board_speaker(false);
}

static float snr_from_columns(const float *cols)
{
    __attribute__((section(".d3_ram"))) static float tmp[SPEC_COLS];   /* scratch (DTCM full; AXI is the decoders' heap) */
    memcpy(tmp, cols, sizeof tmp);
    for (int i = 1; i < SPEC_COLS; ++i) {           /* insertion sort is fine for SPEC_COLS once per frame */
        float v = tmp[i]; int j = i - 1;
        while (j >= 0 && tmp[j] > v) { tmp[j + 1] = tmp[j]; --j; }
        tmp[j + 1] = v;
    }
    float noise = tmp[SPEC_COLS / 2], sig = -200.0f;
    int x0 = s_spec.band_x0, x1 = s_spec.band_x1;
    if (s_spec.marker_x < 0) return 0.0f;           /* no dial on screen */
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (x1 < 0 || x0 >= SPEC_COLS) return 0.0f;     /* the passband is off screen */
    if (x0 < 0) x0 = 0;                              /* narrow views: wider than the screen */
    for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < SPEC_COLS; ++x) if (cols[x] > sig) sig = cols[x];
    float snr = sig - noise;
    return snr < 0 ? 0 : snr;
}

/* S-meter in dBm: passband dBFS minus the tuner gain in use and the calibration constant
 * (SMETER_CAL_DB, against a generator). Stock subtracts the GR flags as here (front_gain_db). */
static float smeter_dbm(float dbfs)
{
    return dbfs - front_gain_db() - SMETER_CAL_DB;
}

/* Panorama: the FFT columns use the same 0 dBFS (a full-scale complex tone) as the
 * passband level, so they go to dBm the same way as the S-meter; a carrier then reads
 * the same on both, and the picture no longer moves with RF gain, LNA/MIX GR, preamp or
 * the overload back-off. The scale's bottom is fixed in dBm and "FFT scale" is the span
 * above it (60 dB: -130 .. -70 dBm, S9+3 at the top). Bench 2026-12-15, 20 m, IF gain 30:
 * the noise was -45 dBFS per column (mid-scale, yellow in the waterfall) while the S-meter
 * read S3; it is now about -120 dBm, dark blue (before the generator calibration: since then
 * the same noise reads 13 dB higher). */
static void spec_to_dbm(float *cols)
{
    const float g = front_gain_db() + SMETER_CAL_DB;
    for (int i = 0; i < SPEC_COLS; ++i) if (cols[i] > SPEC_NO_DATA_DB) cols[i] -= g;
}

/* Audio scope: the audio follows the AGC, so dBFS says nothing about the signal. As in
 * WSJT-X the picture is relative: the noise floor (30th percentile of the passband columns,
 * smoothed over ~1 s) sits SPEC_AUD_FLOOR_DB above the scale's bottom, and "FFT scale"
 * is the span above that, as on the panorama. */
#define SPEC_AUD_FLOOR_DB 10.0f
static void audio_to_scale(float *cols)
{
    __attribute__((section(".d3_ram"))) static float tmp[SPEC_COLS];   /* scratch (DTCM full; AXI is the decoders' heap) */
    static float floor_db;                                              /* 0 = not yet measured */
    /* the floor comes from inside the filter's passband when that is a part of the span: a narrow
     * filter leaves most columns empty, and their low floor pushed the signals off the top (DL8LDN) */
    int c0 = 0, c1 = SPEC_COLS - 1;
    if (s_spec.band_x0 >= 0 && s_spec.band_x1 - s_spec.band_x0 >= 12 && s_spec.band_x1 - s_spec.band_x0 < SPEC_COLS * 3 / 4) {
        c0 = s_spec.band_x0; c1 = s_spec.band_x1 < SPEC_COLS ? s_spec.band_x1 : SPEC_COLS - 1;
    }
    s_spec.au_c0 = c0; s_spec.au_c1 = c1;
    const int cn = c1 - c0 + 1;
    memcpy(tmp, cols + c0, (size_t)cn * sizeof tmp[0]);
    const int q = cn * 3 / 10;
    for (int lo = 0, hi = cn - 1; lo < hi;) {       /* quickselect for the q-th smallest */
        float piv = tmp[(lo + hi) / 2]; int i = lo, j = hi;
        while (i <= j) {
            while (tmp[i] < piv) ++i;
            while (tmp[j] > piv) --j;
            if (i <= j) { float t = tmp[i]; tmp[i] = tmp[j]; tmp[j] = t; ++i; --j; }
        }
        if (q <= j) hi = j; else if (q >= i) lo = i; else break;
    }
    float nf = tmp[q];
    if (floor_db == 0.0f || fabsf(nf - floor_db) > 30.0f) floor_db = nf;   /* first frame, or a jump */
    else floor_db += 0.1f * (nf - floor_db);
    const float g = SPEC_BOTTOM_DBM + SPEC_AUD_FLOOR_DB - floor_db;
    for (int i = 0; i < SPEC_COLS; ++i) cols[i] += g;
}

/* console "emi N" (bench, issue #18): switch the display's and the touch panel's possible noise
 * sources off one by one. Bits: 1 touch chip hibernated (not polled), 2-6 the display SPI clock
 * divided by 4 / 8 / 16 (bits 1-2 = MBR), 8 nothing drawn to the panel (the mirror still gets it),
 * 16 the panel in sleep, 32 the backlight off. The main loop applies it (s_emi_req). */
/* set the UTC clock and the RTC to t (ms since 1970) from the console or the browser page */
static void set_clock_from(int64_t t, const char *src)
{
    const int64_t DAY = 86400000, now = utc_now_ms();
    utc_set_ms(t); s_clock_set = true; s_clock_doubt = false;   /* applied at the next 1 kHz tick: write t, not utc_now_ms() */
    bool r = rtc_write_ms(t);
    const int64_t off = now - t;               /* newlib-nano printf: no %lld; a date change is days off */
    if (off > DAY || off < -DAY) rtt_printf("clock and date set from %s (was %+ld days off)%s\n", src, (long)(off / DAY), r ? ", RTC updated" : ", no RTC");
    else rtt_printf("clock set from %s (was %+ld ms off)%s\n", src, (long)off, r ? ", RTC updated" : ", no RTC");
}

/* Screen off (a short press of the power button), quiet (issue #18): the backlight off, nothing sent
 * to the panel (the screen mirror still gets it), the panel asleep. The main loop hibernates the touch
 * chip meanwhile (only a reset wakes it, so a touch does not wake the screen: the power button does),
 * and wakes it after the panel (its reset and 300 ms boot: the splash covers it) unless touch is off. */
static void screen_quiet(bool dark)
{
    if (dark) {
        lcd_backlight(0);
        gfx_panel_off(true);
        ili9488_sleep(true);
    } else {
        ili9488_sleep(false);
        gfx_panel_off(false);
    }
    rtt_printf("screen %s\n", dark ? "off (panel asleep, touch hibernated)" : "on");
}

static volatile uint16_t s_emi_req;
static uint8_t s_emi;

static void console_request(int rc, int32_t ra, int32_t ra2)
{
    switch (rc) {
    case CMD_GAIN:  s_set.rf_gain = (uint8_t)ra; s_backoff_db = 0; break;
    case CMD_LNA:   s_set.lna_gr = (uint8_t)ra; break;
    case CMD_MIXER: s_set.mix_gr = ra != 0; break;
    case CMD_PGABOOST: s_set.pga_boost_off = ra == 0; break;
    case CMD_ATT:   s_set.att_db = (uint8_t)ra; break;
    case CMD_TUNE:  s_set.freq_hz = (uint32_t)ra * 1000u; break;
    case CMD_CAT_FREQ: s_set.freq_hz = (uint32_t)ra; break;
    case CMD_CAT_MODE: {
        static const int8_t M[10] = { -1, DM_LSB, DM_USB, DM_CW, DM_NFM, DM_AM, DM_USB, DM_CW, -1, DM_USB };
        if (ra >= 0 && ra < 10 && M[ra] >= 0) s_set.mode = (uint8_t)M[ra];
        break; }
    case CMD_CAT_AF: s_set.volume = (uint8_t)(ra / 4 > 63 ? 63 : ra / 4); break;
    case CMD_TONE:  s_tone = ra != 0; rtt_printf("tone %s (1 kHz, -6 dBFS)\n", ra ? "on" : "off"); break;
    case CMD_SPK:   board_speaker(ra != 0); rtt_printf("PE1 speaker enable %s\n", ra ? "high" : "low"); break;
    case CMD_CODEC: codec_write((uint8_t)ra, (uint16_t)ra2); rtt_printf("codec R%ld = 0x%03lx\n", (long)ra, (long)ra2); break;
    case CMD_DCCAL:                            /* sent with the next reg1 write: rewrite it now */
        msi001_set_dccal((uint8_t)(ra & 7), (ra & 8) != 0);
        apply_if_gain();
        rtt_printf("dccal mode %ld%s (reg1 bits 0x%05lx)\n", (long)(ra & 7), (ra & 8) ? " speed-up" : "", (unsigned long)msi001_dccal_bits());
        break;
    case CMD_UTC: {                            /* ra: ms since midnight; ra2: days since 1970, or -1 (keep the date) */
        const int64_t DAY = 86400000;
        int64_t now = utc_now_ms(), t = now - now % DAY + ra;
        if (ra2 >= 0) t = (int64_t)ra2 * DAY + ra;
        else {
            if (t - now >  DAY / 2) t -= DAY;
            if (now - t >  DAY / 2) t += DAY;
            if (t < 0) t += DAY;
        }
        set_clock_from(t, "host");
        break; }
    case CMD_PRESEL: fe_force_lf((uint8_t)ra); rtt_printf("preselector forced to 0x%02lx\n", (long)ra); break;
    case CMD_STATUS:
        /* two lines: rtt_printf formats into 160 bytes */
        {   /* the boot's reset line again, and what the last fault or hang left (BKP3-7 survive a reset) */
            uint32_t r[5]; fault_regs(r);
            if (fault_last2()[0]) { rtt_printf("%s\n", fault_last2()); rtt_printf("%s\n", fault_last3()); }
            rtt_printf("%s\nfault registers (last fault or hang): %08lx %08lx %08lx %08lx %08lx\n", fault_last(),
                       (unsigned long)r[0], (unsigned long)r[1], (unsigned long)r[2], (unsigned long)r[3], (unsigned long)r[4]);
        }
        rtt_printf("stack: interrupts %lu of %lu bytes, ui task %lu of %lu, decode task %lu of %lu,\n",
                   (unsigned long)fault_stack_used(), (unsigned long)fault_stack_size(),
                   (unsigned long)rtos_task_stack_used(), (unsigned long)rtos_task_stack_size(),
                   (unsigned long)(sizeof s_dect_stack - uxTaskGetStackHighWaterMark(s_dect) * sizeof(StackType_t)),
                   (unsigned long)sizeof s_dect_stack);
        rtt_printf("       stream task %lu of %lu, usb task %lu of %lu, pan task %lu of %lu bytes used at most\n",
                   (unsigned long)(sizeof s_strm_stack - uxTaskGetStackHighWaterMark(s_strm) * sizeof(StackType_t)),
                   (unsigned long)sizeof s_strm_stack, (unsigned long)usb_task_stack_used(), (unsigned long)usb_task_stack_size(),
                   (unsigned long)(sizeof s_pant_stack - uxTaskGetStackHighWaterMark(s_pant) * sizeof(StackType_t)),
                   (unsigned long)sizeof s_pant_stack);
        { struct mallinfo mi = mallinfo();
          rtt_printf("heap: %lu bytes in use, %lu free (%lu in the arena + %lu never claimed)\n", (unsigned long)mi.uordblks,
                     (unsigned long)(mi.fordblks + heap_unclaimed()), (unsigned long)mi.fordblks, (unsigned long)heap_unclaimed()); }
        rtt_printf("autosave: changed_at %lu now %lu, set!=hw %d, set!=saved %d\n", (unsigned long)s_changed_at,
                   (unsigned long)board_millis(), memcmp(&s_set, &s_hw, sizeof s_set) != 0, memcmp(&s_set, &s_saved, sizeof s_set) != 0);
        /* one line a call: rtt_printf formats into 160 bytes (all in one call lost the end) */
        rtt_printf("%s\n", clock_report()); rtt_printf("%s\n", s_boot_fram);
        rtt_printf("%s\n", s_clock_set ? "clock: set" : s_boot_clock); rtt_printf("%s\n", s_boot_touch);
        rtt_printf("settings record %u bytes, %s\n", (unsigned)sizeof(settings_t), memcmp(&s_set, &s_saved, sizeof s_set) ? "unsaved changes" : "saved");
        rtt_printf("battery raw %u (%lu mV)\n", battery_adc_read(), (unsigned long)battery_mv(battery_adc_read()));
        {   /* the RTC against the running clock, time of day only (the RTC's date may be a stand-in) */
            int64_t r; long d = 0; const bool have = rtc_read_ms(&r);
            if (have) { const int64_t DAY = 86400000, dd = ((r - utc_now_ms()) % DAY + DAY) % DAY; d = (long)(dd > DAY / 2 ? dd - DAY : dd); }
            rtt_printf("RTC %s, trim %+.1f ppm, drift window %.1f h of 2, RTC - clock %+ld ms\n> ", rtc_ok() ? "running" : "off",
                       (double)rtc_trim_ppm(), rtc_drift_hours(&s_rdrift, board_millis()), d);
        }
        return;
    case CMD_SAVE: save_settings("console"); rtt_printf("> "); return;
#if COOEE_NN
    case CMD_NNBENCH: nn_bench(); start_decoder(dec_run()); rtt_printf("> "); return;
#endif
#if COOEE_CNR
    case CMD_NRBENCH: nr_bench(); rtt_printf("> "); return;
#endif
    case CMD_AR:                                      /* the power-off prosign, then the audio as set */
        power_off_ar();
        s_off_mute = false;                           /* the receiver again */
        codec_set_output((codec_out_t)s_set.out); codec_set_volume(s_set.volume);
        board_speaker(!mirror_speaker_muted());
        rtt_printf("AR played (%.0f wpm, %.0f Hz)\n> ", (double)AR_WPM, (double)AR_PITCH_HZ);
        return;
    case CMD_EMI: s_emi_req = (uint16_t)(0x100u | (uint32_t)ra); return;   /* the main loop applies it */
    case CMD_HANGTEST: {                              /* the watchdog test: this never returns, the radio resets */
        if (ra == 3) {                                /* the stream task stops checking in; the main loop runs on */
            rtt_printf("hangtest 3: the stream task stops; reset in about 3 s (the supervisor records it)\n> ");
            s_strm_hang = true;
            return;
        }
        rtt_printf("hangtest %ld: the ui task stops%s\n", (long)ra,   /* ui check-in limit 3 s; the IWDG about 8 s */
                   ra == 2 ? " with interrupts off; reset in about 8 s (the IWDG alone resets: no record)"
                           : "; reset in about 3 s (the supervisor records it)");
        const uint32_t t0 = board_millis();
        while (board_millis() - t0 < 300u) {}         /* the USB pump sends the line meanwhile */
        if (ra == 2) __disable_irq();
        for (;;) { __asm volatile("nop"); }
    }
    case CMD_HOPTEST: hop_test((int)ra); rtt_printf("> "); return;
    case CMD_IQSHAPE: iq_shape(); rtt_printf("> "); return;
    case CMD_FLASHINFO: {                            /* registers only: nothing is erased or written */
        uint32_t id = DBGMCU->IDCODE, os = FLASH->OPTSR_CUR;
        rtt_printf("chip: DEV_ID 0x%03lx REV_ID 0x%04lx, flash size register %u KB\n", (unsigned long)(id & 0xFFF),
                   (unsigned long)(id >> 16), (unsigned)*(const volatile uint16_t *)FLASHSIZE_BASE);
        rtt_printf("OPTSR_CUR 0x%08lx: RDP 0x%02lx, SWAP_BANK %lu, SECURITY %lu, BOR %lu; OPTCR 0x%08lx; BOOT_CUR 0x%08lx\n",
                   (unsigned long)os, (unsigned long)((os >> 8) & 0xFF), (unsigned long)(os >> 31), (unsigned long)((os >> 21) & 1),
                   (unsigned long)((os >> 2) & 3), (unsigned long)FLASH->OPTCR, (unsigned long)FLASH->BOOT_CUR);
        rtt_printf("bank 1: WPSN 0x%08lx (nWRP bits 0x%02lx: 0 = sector protected), PRAR 0x%08lx, SCAR 0x%08lx, SR 0x%08lx, CR 0x%08lx\n",
                   (unsigned long)FLASH->WPSN_CUR1, (unsigned long)(FLASH->WPSN_CUR1 & 0xFF), (unsigned long)FLASH->PRAR_CUR1,
                   (unsigned long)FLASH->SCAR_CUR1, (unsigned long)FLASH->SR1, (unsigned long)FLASH->CR1);
        rtt_printf("bank 2: WPSN 0x%08lx (nWRP bits 0x%02lx: 0 = sector protected), PRAR 0x%08lx, SCAR 0x%08lx, SR 0x%08lx, CR 0x%08lx\n",
                   (unsigned long)FLASH->WPSN_CUR2, (unsigned long)(FLASH->WPSN_CUR2 & 0xFF), (unsigned long)FLASH->PRAR_CUR2,
                   (unsigned long)FLASH->SCAR_CUR2, (unsigned long)FLASH->SR2, (unsigned long)FLASH->CR2);
        rtt_printf("> ");
        return; }
    case CMD_HEAP: {                           /* the heap's blocks: why a big decoder found no room */
        __attribute__((section(".d2_ram"))) static heap_chunk_t hc[96];
        const int n = heap_chunks(hc, 96);
        if (n < 0) { rtt_printf("heap: the chunk chain is broken\n> "); return; }
        uint32_t big = 0;
        for (int i = 0; i < n; ++i) if (!hc[i].used && hc[i].size > big) big = hc[i].size;
        if (n && !hc[n - 1].used) big = hc[n - 1].size + (uint32_t)heap_unclaimed() > big ? hc[n - 1].size + (uint32_t)heap_unclaimed() : big;
        else if ((uint32_t)heap_unclaimed() > big) big = (uint32_t)heap_unclaimed();
        rtt_printf("heap: %d blocks, %lu bytes never claimed; largest free piece %lu bytes (with the unclaimed top)\n",
                   n, (unsigned long)heap_unclaimed(), (unsigned long)big);
        for (int i = 0; i < n; ++i) {
            rtt_printf("  +%6lu %6lu %s\n", (unsigned long)hc[i].off, (unsigned long)hc[i].size, hc[i].used ? "used" : "free");
            if (i % 40 == 39) board_delay_ms(20);
        }
        rtt_printf("> ");
        return; }
    case CMD_MON: {                            /* the signal monitor (ui/sigmon.c) */
        if (ra == 6) {                         /* the spurs (MONITOR > SPUR) */
            const sigmon_spur_t *sp;
            const int ns = ui_spurs(&sp);
            rtt_printf("monitor spurs: %d of %d (SPUR, with a 50 ohm load; mon unspur forgets them)\n", ns, SIGMON_SPUR_CAP);
            for (int k = 0; k < ns; ++k) rtt_printf("  %10.2f kHz  +-%u Hz\n", sp[k].hz / 1000.0, (unsigned)sp[k].half_hz);
            rtt_printf("> ");
            return;
        }
        if (ra && ui_mon_cmd((int)ra)) spurs_store();
        const sigmon_t *mon = ui_mon();
        if (!mon) { rtt_printf("monitor: off (mon on, or DECODE > MONITOR)\n> "); return; }
        const uint32_t now = ui_mon_now(board_millis());          /* LISTEN: the table as held */
        __attribute__((section(".d2_ram"))) static uint8_t ix[SIGMON_CAP];
        char line[SIGMON_LINE + 8];
        int live = 0;
        const int n = sigmon_list(mon, SM_BY_FREQ, now, ix, SIGMON_CAP);
        sigmon_count(mon, now, &live);
        rtt_printf("monitor: %d signals, %d live; floor %.1f dBm, threshold %.0f dB; %lu frames, %lu evicted, %lu dropped\n",
                   n, live, (double)mon->floor_db, (double)mon->thr_db, (unsigned long)mon->frames,
                   (unsigned long)mon->evicted, (unsigned long)mon->dropped);
        if (n) { sigmon_header(line, sizeof line); rtt_printf("%s\n", line); }
        for (int k = 0; k < n; ++k) {
            sigmon_line(mon, ix[k], now, line, sizeof line); rtt_printf("%s\n", line);
            if (k % 40 == 39) { wdg_kick(); rtos_sleep_ms(20); }   /* 256 rows are 10 KB: let the 8 KB console ring drain */
        }
        rtt_printf("> ");
        return; }
    case CMD_SCAN: {                           /* MONITOR > SCAN */
        if (ra >= 10) ui_scan_cmd(UI_SCAN_RUN, (uint32_t)ra * 1000u, (uint32_t)ra2 * 1000u);
        else if (ra) ui_scan_cmd(ra == 1 ? UI_SCAN_OFF : ra == 2 ? UI_SCAN_LISTEN : UI_SCAN_RUN, 0, 0);
        monitor_sync();                        /* now, so the answer says what it does */
        static const char *const SN[] = { "off", "sweeping", "listening" };
        const sigmon_t *mon = ui_mon();
        int live = 0;
        const int n = mon ? sigmon_count(mon, ui_mon_now(board_millis()), &live) : 0;
        rtt_printf("scan: %s, %lu-%lu kHz, %d steps; sweep %lu ms, %lu sweeps; monitor %s, %d signals, %d live\n> ",
                   SN[s_scan.st < 3 ? s_scan.st : 0], (unsigned long)(s_scan.from / 1000u), (unsigned long)(s_scan.to / 1000u),
                   s_scan.st ? scan_steps() : 0, (unsigned long)s_scan.tm.ms, (unsigned long)s_scan.tm.sweeps,
                   mon ? "on" : "off", n, live);
        return; }
    case CMD_FRAMSCAN:
        for (uint32_t blk = 0; blk < 32; ++blk) {
            uint8_t b[64]; int last = -1, nz = 0, nf = 0;
            for (uint32_t o = 0; o < 1024; o += 64) {
                fram_read((uint16_t)(blk * 1024 + o), b, 64);
                for (int i = 0; i < 64; ++i) { if (b[i] != 0) nz++; if (b[i] != 0xff) { nf++; } if (b[i] != 0 && b[i] != 0xff) last = (int)(o + i); }
            }
            rtt_printf("fram %04lx: %s nonzero %d non-ff %d last-mixed +%d\n", (unsigned long)blk * 1024,
                       nz == 0 ? "all 00" : nf == 0 ? "all ff" : "used  ", nz, nf, last);
        }
        rtt_printf("> ");
        return;
    case CMD_FRAM: {
        uint8_t b[32]; bool ok = fram_read((uint16_t)ra, b, sizeof b);
        rtt_printf("fram %04lx:", (long)ra);
        for (int i = 0; i < 32; ++i) rtt_printf(" %02x", b[i]);
        rtt_printf("%s\n> ", ok ? "" : " (bus error)");
        return; }
    case CMD_MODE: { static const uint8_t M[7] = { DM_AM, DM_USB, DM_LSB, DM_NFM, DM_WFM, DM_CW, DM_SAM }; s_set.mode = M[ra]; break; }
    case CMD_DEC:                                    /* "dec rs41|imet|c50": SONDE with its type (console.c) */
        _Static_assert(DEC_SONDE == 6, "console.c names SONDE by number");
        _Static_assert(DEC_CW == 1, "console.c names CW by number");
        s_set.decoder = (uint8_t)(ra & 0xFF);
        if ((ra >> 8) & 0xFF) s_set.sonde_type = (uint8_t)(((ra >> 8) & 0xFF) - 1);
        _Static_assert(DEC_RTTY == 2, "console.c names RTTY by number");
        if ((ra >> 16) && s_set.decoder == DEC_CW) s_set.cw_deep = (uint8_t)((ra >> 16) - 1);
        if ((ra >> 16) && s_set.decoder == DEC_RTTY) s_set.rtty_deep = (uint8_t)((ra >> 16) - 1);
        break;
    case CMD_MYCALL: {
        uint32_t a[2] = { (uint32_t)ra, (uint32_t)ra2 };
        memset(s_set.mycall, 0, sizeof s_set.mycall);
        for (int i = 0; i < 8; ++i) s_set.mycall[i] = (char)(a[i / 4] >> (8 * (i % 4)));
        rtt_printf("mycall %s (FT8/FT4 a-priori)\n", s_set.mycall);
        break; }
    case CMD_QTH: {
        const uint32_t a[2] = { (uint32_t)ra, (uint32_t)ra2 };
        char q[9] = {0};
        for (int i = 0; i < 8; ++i) q[i] = (char)(a[i / 4] >> (8 * (i % 4)));
        double la, lo;
        if (geo_locator_to_latlon(q, &la, &lo)) {
            memset(s_set.qth, 0, sizeof s_set.qth);
            memcpy(s_set.qth, q, 8);
            rtt_printf("qth %s = %.4f %.4f (balloon distance/bearing from here)\n", s_set.qth, la, lo);
        } else rtt_printf("qth: '%s' is not a 4, 6 or 8 character locator\n", q);
        break; }
    case CMD_MEM: {
        static const uint8_t M[7] = { DM_AM, DM_USB, DM_LSB, DM_NFM, DM_WFM, DM_CW, DM_SAM };
        int n = (int)(ra & 0xff) - 1, m = (int)((ra >> 8) & 0xff) - 1;
        if (n < 0 || n >= (int)SET_NMEM || m >= 7) break;
        mem_cell_t *c = settings_mem(&s_set, (unsigned)n);
        if (m < 0) { memset(c, 0, sizeof *c); rtt_printf("memory M%d cleared\n", n + 1); }
        else {
            c->used = 1; c->freq_hz = (uint32_t)ra2; c->mode = M[m];
            c->bw_lo = s_set.bw_lo[c->mode]; c->bw_hi = s_set.bw_hi[c->mode];
            rtt_printf("memory M%d (page %d) = %lu Hz %s\n", n + 1, n / 16 + 1, (unsigned long)c->freq_hz, ui_mode_name(c->mode));
        }
        ui_full_redraw();
        apply_settings();                     /* marks the settings changed: autosave */
        rtt_printf("> ");
        return; }
    case CMD_PREAMP: s_set.preamp = ra != 0; break;
    case CMD_OUT:    s_set.out = (uint8_t)ra; break;
    default: break;
    }
    apply_settings();
    if (rc == CMD_CAT_FREQ || rc == CMD_CAT_MODE || rc == CMD_CAT_AF) return;     /* CAT: no console echo */
    if (rc == CMD_TONE || rc == CMD_SPK || rc == CMD_CODEC || rc == CMD_DCCAL || rc == CMD_UTC || rc == CMD_PRESEL) rtt_printf("> ");
    else rtt_printf("set: dial %lu Hz %s, IF gain %d dB%s, LNA/MIX1 GR %s, MIX/MIX2 GR %s, preamp %s, att %u dB, PGA boost %s\n> ",
                    (unsigned long)s_set.freq_hz, ui_mode_name(s_set.mode), eff_gain(), rf_agc_on() ? " (AGC)" : "", s_set.lna_gr == 2 ? (lna_on(&s_set, s_set.freq_hz) ? "auto (on)" : "auto (off)") : s_set.lna_gr ? "on" : "off",
                    s_set.mix_gr ? "on" : "off", s_set.preamp ? "on" : "off", s_set.att_db, s_set.pga_boost_off ? "off" : "on");
}

/* HARD > HW Status: fill the lines (once a second while on show) */
extern uint32_t _sidata, _sdata, _edata;
/* one HW Status line, cut to the width on show */
static void hwl(char *d, const char *fmt, ...)
{
    char t[64];
    va_list ap; va_start(ap, fmt); vsnprintf(t, sizeof t, fmt, ap); va_end(ap);
    size_t n = strnlen(t, UI_HW_CHARS);
    memcpy(d, t, n); d[n] = 0;
}
static void hw_fill(uint32_t now)
{
    ui_hw_t *h = &s_hwv.hw;
    char (*L)[UI_HW_CHARS + 1] = h->line[0], (*R)[UI_HW_CHARS + 1] = h->line[1];
    /* DSP load and I/Q block rate since the last fill (the 5 s log report zeroes the
     * counters: then keep the last value) */
    uint32_t blk = s_isr_blocks, cyc = s_isr_cycles, dt = now - s_hwv.at;
    uint32_t rate = 0;
    if (s_hwv.shown && blk > s_hwv.blk && cyc >= s_hwv.cyc && dt) {
        s_hwv.load = (float)(cyc - s_hwv.cyc) / (float)(blk - s_hwv.blk)
                   / ((float)clock_cpu_hz() * SAI_FRAMES / HAL_SAI_FS_HZ) * 100.0f;
        rate = (blk - s_hwv.blk) * 1000u / dt;
    }
    s_hwv.blk = blk; s_hwv.cyc = cyc; s_hwv.at = now;

    uint32_t rev = DBGMCU->IDCODE >> 16;
    unsigned flash_kb = *(const volatile uint16_t *)FLASHSIZE_BASE;
    uint32_t img = (uint32_t)((uintptr_t)&_sidata - 0x08000000u) + (uint32_t)((uintptr_t)&_edata - (uintptr_t)&_sdata);
    hwl(L[0], "Firmware %.16s", FW_GIT_REV);
    hwl(L[1], "MCU      STM32H743 rev %s", rev == 0x2003 ? "V" : rev == 0x1003 ? "Y" : "?");
    hwl(L[2], "CPU      %lu MHz", (unsigned long)(clock_cpu_hz() / 1000000u));
    hwl(L[3], "Flash    %u KB", flash_kb);
    hwl(L[4], "SRAM     1 MB");
    hwl(L[5], "Tuner    MSI001, IF %d%s", eff_gain(), rf_agc_on() ? " AGC" : "");
    hwl(L[6], "Codec    NAU88C22");
    uint8_t tc = s_hwv.touch_chip;
    if (!s_hwv.touch_ok) hwl(L[7], "Display  ILI9488, no touch");
    else if (tc == 0x64 || tc == 0x36 || tc == 0x06) hwl(L[7], "Display  ILI9488, %s", tc == 0x64 ? "FT6336U" : tc == 0x36 ? "FT6236" : "FT6206");
    else hwl(L[7], "Display  ILI9488, id %02x", tc);
    hwl(L[8], "Ref osc  %s", clock_failures() ? "HSI (TCXO fail)" : "TCXO 22 MHz");

    struct mallinfo mi = mallinfo();
    unsigned long hu = (unsigned long)mi.uordblks, hf = (unsigned long)(mi.fordblks + heap_unclaimed());
    if (s_hwv.load >= 0) hwl(R[0], "DSP load %.1f %%", (double)s_hwv.load);
    else hwl(R[0], "DSP load ...");
    hwl(R[1], "Heap     %lu of %lu KB", (hu + 1023) / 1024, (hu + hf) / 1024);
    hwl(R[2], "Stack    %.1f/%.1f, %.1f/%.1f KB", (double)fault_stack_used() / 1024.0, (double)fault_stack_size() / 1024.0,
        (double)rtos_task_stack_used() / 1024.0, (double)rtos_task_stack_size() / 1024.0);
    hwl(R[3], "FW size  %lu of 1024 KB", (unsigned long)((img + 1023) / 1024));
    if (rate) hwl(R[4], "I/Q      %lu kHz, %lu/s", (unsigned long)(HAL_SAI_FS_HZ / 1000u), (unsigned long)rate);
    else hwl(R[4], "I/Q      %lu kHz", (unsigned long)(HAL_SAI_FS_HZ / 1000u));
    hwl(R[5], "Audio    %lu underruns", (unsigned long)s_aout.underruns);
    if (s_st.batt_mv) hwl(R[6], "Battery  %lu.%02lu V, %d %%", (unsigned long)(s_st.batt_mv / 1000u),
                               (unsigned long)(s_st.batt_mv % 1000u / 10u), s_st.batt_pct < 0 ? 0 : s_st.batt_pct);
    else hwl(R[6], "Battery  ?");
    uint32_t iu, io, au, ao; bool ion, aon; usb_audio_stats(&iu, &io, &au, &ao, &ion, &aon);
    hwl(R[7], "USB      audio %s", !s_set.usb_audio ? "off" : (ion || aon) ? "on" : "idle");
    uint32_t up = now / 1000u;
    hwl(R[8], "Uptime   %luh %02lum %02lus", (unsigned long)(up / 3600u), (unsigned long)(up / 60u % 60u), (unsigned long)(up % 60u));
}

/* main() hands these to the ui task (FreeRTOS: main's own stack frame is gone by then) */
static bool s_boot_tid;
static ft6x36_info_t s_boot_ti;
static uint32_t s_boot_splash_at;
static void ui_task(void *arg);

int main(void)
{
    {   /* our vector table. After a reset the core takes it from the boot address, but when the ROM
         * DFU bootloader leaves after a flash it jumps here without a reset, VTOR still on its own
         * table: our interrupts then reach our handlers only through the ROM's, which work from its
         * data in AXI SRAM. Zeroing that (below) left the radio hanging at its first SysTick after a
         * flash (issue #21 fix, bench 2026-12-26: VTOR 0x1FFxxxxx at entry after a flash). */
        extern uint32_t g_pfnVectors[];
        SCB->VTOR = (uint32_t)g_pfnVectors;
        __DSB(); __ISB();
    }
    {   /* ITCM working buffers (linker .itcm_bss, NOLOAD): zero them like .bss */
        extern uint32_t _sitcm[], _eitcm[];
        for (volatile uint32_t *p = _sitcm; p < _eitcm; ++p) *p = 0;
    }
    {   /* AXI SRAM statics (linker .axisram, NOLOAD): zero them like .bss too. The startup code
         * clears only .bss; after a power-on AXI SRAM holds random bits, after a reset whatever
         * was there. Issue #21: from 6698478 a random s_hop.armed/nblk made the I/Q interrupt
         * write outside s_hop, so the radio started once after flashing and then looped from
         * power-on. Flags that must outlive a reset are in the RTC backup registers. */
        extern uint32_t _saxisram[], _heap_start[];
        for (volatile uint32_t *p = _saxisram; p < _heap_start; ++p) *p = 0;
    }
    {   /* D2 and D3 SRAM statics (.d2_dma, .d2_ram, .d3_ram, NOLOAD) too, so no static anywhere
         * starts random. D2 SRAM needs its clocks on first (a write with them off faults);
         * board_init sets them again. Before any DMA starts, the cache still off. */
        RCC->AHB2ENR |= RCC_AHB2ENR_D2SRAM1EN | RCC_AHB2ENR_D2SRAM2EN | RCC_AHB2ENR_D2SRAM3EN;
        (void)RCC->AHB2ENR;
        __DSB();
        extern uint32_t _sd2ram[], _ed2ram[], _sd3ram[], _ed3ram[];
        for (volatile uint32_t *p = _sd2ram; p < _ed2ram; ++p) *p = 0;
        for (volatile uint32_t *p = _sd3ram; p < _ed3ram; ++p) *p = 0;
    }
    dfu_boot_check();                 /* stock: volume-encoder button held at power-on -> USB DFU */
    clock_init();
    mpu_cache_init();
    board_init();
    utc_init(0);
    {   /* newlib's float formatting (dtoa) mallocs small buffers on first use and keeps them.
         * Make them now, at the bottom of the heap: made later, one lands after a big decoder
         * block (RTTY-DEEP's "%.0f s window"), and when that block is freed the heap is split
         * (bench 2026-12-15: CW-DEEP could not get 278 KB of 351 KB free). */
        char b[64];
        snprintf(b, sizeof b, "%.3f %.1f %g %g", 123456789.123, 1e-7, 1e30, -2.5e-30);
    }
    rtt_printf("\nCooee SDR %s - CPU %lu MHz, SAI Fs %lu Hz\n", FW_GIT_REV,
               (unsigned long)(clock_cpu_hz() / 1000000u), (unsigned long)HAL_SAI_FS_HZ);
    rtt_printf("%s\n", clock_report());
    rtt_printf("%s\n", fault_report());
    if (fault_last2()[0]) { rtt_printf("%s\n", fault_last2()); rtt_printf("%s\n", fault_last3()); }
    if (board_off_report()) rtt_printf("%s\n", board_off_report());
    rtt_printf("boot: DFU check read PA1 %s (0 = knob held)\n", dfu_boot_pa1_reads());

    /* clock from the RTC (stock keeps it on LSE + backup battery) */
    bool rtc = rtc_start();
    int64_t t_rtc;
    bool power_reset, from_standby;
    board_boot_kind(&power_reset, &from_standby);
    const clock_trust_t ct = clock_trust_at_boot(rtc && rtc_read_ms(&t_rtc), power_reset, from_standby);
    if (ct != CLOCK_UNSET) {
        utc_set_ms(t_rtc); s_clock_set = true; s_clock_doubt = ct == CLOCK_RTC_DOUBT;
        snprintf(s_boot_clock, sizeof s_boot_clock, "clock: from RTC%s", s_clock_doubt ? ", after a loss of supply: it may be off (sync it)" : "");
    }
    else snprintf(s_boot_clock, sizeof s_boot_clock, "clock: %s (set it with make settime or the CLOCK menu)", rtc ? "RTC not set yet" : "no LSE crystal / RTC");
    rtt_printf("%s\n", s_boot_clock);

    /* settings from FRAM */
    bool fram = fram_init();
    set_load_t ld = fram ? settings_load(&s_set, fram_rd) : SET_IO_ERROR;
    s_save_ok = fram && (ld == SET_LOADED || ld == SET_BLANK || ld == SET_BAD_CRC);
    snprintf(s_boot_fram, sizeof s_boot_fram, "settings: FRAM id %08lx, %s%s", fram ? (unsigned long)fram_id() : 0ul,
               ld == SET_LOADED ? "loaded" : ld == SET_BLANK ? "area blank, defaults" : ld == SET_FOREIGN ? "area holds other data, defaults, saving OFF" :
               ld == SET_BAD_CRC ? "record damaged, defaults" : "FRAM not answering, defaults", s_save_ok ? "" : " (not saving)");
    rtt_printf("%s\n", s_boot_fram);
    if (ld != SET_LOADED) settings_defaults(&s_set);
    /* safe boot: after a crash or hang, start with the decoder off so a state that
     * hangs at start-up cannot lock the radio in a reset loop (not saved) */
    if (fault_last_crashed() && (s_set.decoder != DEC_OFF || s_set.usb_audio)) {
        rtt_printf("safe boot after a crash/hang: decoder %u and USB audio off for this boot\n", s_set.decoder);
        s_set.decoder = DEC_OFF;
        s_set.usb_audio = 0;
    }
    s_saved = s_set;
    /* the RTC's trim (app/rtc_drift.c): the calibration register keeps it while the coin cell
     * lasts; after the backup domain was reset (cell out or flat) put the saved one back */
    if (rtc && rtc_trim_ppm() == 0.0f && s_set.rtc_trim_dppm) {
        rtc_set_trim_ppm(s_set.rtc_trim_dppm / 10.0f);
        rtt_printf("RTC trim restored from the settings: %+.1f ppm\n", (double)rtc_trim_ppm());
    }

    {   /* screen mirror for the browser page (third USB port); ring in D3 SRAM */
        static const mirror_port_t port = { board_millis, mirror_wait_idle, FW_GIT_REV };
        MIRROR_RAM_SECTION static uint8_t ring[32768];
        mirror_init(ring, sizeof ring, &port);
    }
    if (fram) {                       /* the decoder frequency lists (browser page) */
        set_load_t pl = band_plan_load(fram_rd);
        s_plan_save_ok = pl == SET_LOADED || pl == SET_BLANK || pl == SET_BAD_CRC;
        s_plan_stored = pl == SET_LOADED;
        if (pl == SET_BAD_CRC) band_plan_reset();
        rtt_printf("band plan: %s\n", pl == SET_LOADED ? "from the FRAM" : pl == SET_BLANK ? "defaults (none stored)" :
                   pl == SET_BAD_CRC ? "record damaged, defaults" : "not available");
        sigmon_spur_t sp[SIGMON_SPUR_CAP];          /* 480 bytes of the boot stack: ui.c keeps its own copy */
        int nsp = 0;
        const set_load_t sl = s_plan_save_ok ? spurs_load(fram_rd, sp, &nsp) : SET_FOREIGN;   /* inside the band plan's area */
        s_spur_save_ok = sl == SET_LOADED || sl == SET_BLANK || sl == SET_BAD_CRC;
        ui_spurs_set(sp, nsp);
        rtt_printf("monitor spurs: %d, %s\n", nsp, sl == SET_LOADED ? "from the FRAM" : sl == SET_BLANK ? "none stored" :
                   sl == SET_BAD_CRC ? "record damaged" : "not available");
    }
    usb_audio_boot_check();
    bool usba_test = g_usb_audio;
    if (s_set.usb_audio) usb_audio_enable();
    usb_init();
    if (usba_test) rtt_printf("USB audio TEST BOOT: 16 kHz audio + 160 kHz I/Q, watchdog on; any reset reverts\n");
    else if (g_usb_audio) rtt_printf("USB audio: on (HARD menu); 16 kHz audio + 160 kHz I/Q\n");

    lcd_bus_init();
    ili9488_init();
    gfx_init();
    gfx_font_set(s_set.font);         /* VISUAL > Font, the splash too */
    ui_splash_show();                 /* drawn before the backlight comes on */
    uint32_t splash_at = board_millis();
    lcd_backlight(s_set.bright_max);
    spec_init(&s_spec);
    spec_fft_init();
    touch_bus_init();
    ft6x36_info_t ti;
    bool tid = ft6x36_init(&ti);
    if (tid) snprintf(s_boot_touch, sizeof s_boot_touch, "touch controller: chip 0x%02x, vendor 0x%02x, firmware 0x%02x%s (try %u)",
                      ti.chip, ti.vendor, ti.fw, ti.configured ? "" : ", unknown chip: polled with its own settings", ti.tries);
    else snprintf(s_boot_touch, sizeof s_boot_touch, "touch controller: NOT FOUND (no answer on I2C3 0x38 after %u tries)", ti.tries);
    rtt_printf("%s\n", s_boot_touch);

    fe_init();
    msi001_init();
    for (int i = 0; i < 160; ++i) s_tone_tab[i] = (int16_t)(16384.0f * sinf(6.2831853f * (float)i / 160.0f));
    for (int i = 0; i < CLICK_N; ++i)
        s_click_tab[i] = (int16_t)(11300.0f * sinf(6.2831853f * 2500.0f * (float)i / 160000.0f) * expf(-(float)i / 480.0f));
    rx_init(&s_rx);
    aout_init(&s_aout);
    s_aout.agc_bypass = 1;
    nb_init(&s_nb);
    if (audio_proc_init(&s_ap) != 0) rtt_printf("audio_proc: init FAILED (NR off)\n");
    input_init(s_set.enc1_rev, s_set.enc2_rev);

    sonde_iq_init(&s_siq, NULL, 0);   /* the 32 kHz I/Q taps: filter + NCO (no ring until a decoder needs one) */
    sonde_iq_init(&s_siq2, NULL, 0);
    wide_iq_init(&s_wiq, NULL, 0);
    sai_dma_start();                  /* stock order: DMA + SAI first (MCLK running) ... */
    board_delay_ms(10);
    codec_init();                     /* ... then the codec */
    board_delay_ms(300);
    ts_init();
    rf_agc_init(&s_rfagc, 40);
    s_hw_valid = false;
    apply_settings();
    board_speaker(true);
    s_running = true;
    stack_paint();
    wdg_start();
    rtt_printf("tune dial %lu Hz %s\n", (unsigned long)s_set.freq_hz, ui_mode_name(s_set.mode));

    /* FreeRTOS (branch freertos-port, phase 1): the main loop below runs as the one task, on the
     * lower part of the old stack area; the scheduler takes over the main stack for interrupts */
    s_boot_tid = tid; s_boot_ti = ti; s_boot_splash_at = splash_at;
    s_decq = xQueueCreateStatic(DECQ_N, sizeof(decq_msg_t), s_decq_buf, &s_decq_q);
    /* the decode task below the main loop; supervised only while it decodes (12 s: WSPR took up to 4.2 s) */
    s_dect = rtos_task_add(dec_task, "deco", 1, s_dect_stack, sizeof s_dect_stack, &s_dect_tcb, 12000u, false);
    s_iq_mx = xSemaphoreCreateRecursiveMutexStatic(&s_iq_mx_buf);
    s_pan_mx = xSemaphoreCreateMutexStatic(&s_pan_mx_buf);
    s_strm = rtos_task_add(stream_task, "strm", 3, s_strm_stack, sizeof s_strm_stack, &s_strm_tcb, 3000u, true);
    s_pant = rtos_task_add(pan_task, "pan", 1, s_pant_stack, sizeof s_pant_stack, &s_pant_tcb, 3000u, false);
    usb_task_start();
    rtos_start(ui_task, "ui", 2);   /* the main loop: what is left there is the UI */
}

/* the decoder audio ring (2 s) into the decoder that runs: s_strm_dec (see its declaration) */
static void stream_audio(void)
{
    /* ITCM (CPU only, zero-wait). 256 samples (16 ms; was 1024 in the main loop): a 4 ms pass
     * takes 64, and the loop below catches up after a delay. The rest of the old buffer's ITCM
     * went to the stream task's stack. */
    __attribute__((section(".itcm_bss"))) static float buf[256];
    static uint32_t rd;
    const int d = s_strm_dec;
    if (d == DEC_OFF) { rd = s_dw; return; }
    /* FT8/FT4: while a captured slot waits for its decode, leave the audio in the ring and catch up
     * afterwards (up to 128 ms a pass), as the bare-metal loop did; pushed now, the decoder would drop
     * it and start the next slot late. The ring's 2.05 s bounds the decode (deadline 1.85 s) */
    const bool ftx = d == DEC_FT8 || d == DEC_FT4;
    if (ftx && !ftx_rx_wants_audio()) return;
    uint32_t seq, w; int64_t w_utc;
    do { seq = s_dw_seq; w = s_dw; w_utc = s_dw_utc; } while (seq != s_dw_seq || (seq & 1u));
    if (w - rd > DRING) { s_dring_lost += w - rd - DRING; rd = w - DRING; }   /* fell 2 s behind */
    for (int k = 0; k < 8 && w != rd && (!ftx || ftx_rx_wants_audio()); ++k) {   /* up to 128 ms of audio a pass */
        const uint32_t avail = w - rd;
        const uint32_t n = avail > 256 ? 256 : avail;
        for (uint32_t i = 0; i < n; ++i) buf[i] = s_dring[(rd + i) % DRING];
        int64_t t0 = w_utc - (int64_t)(w - rd) * 1000 / RX_FS_OUT;
        if (d == DEC_FT8 || d == DEC_FT4) ftx_rx_push(buf, n, t0);
#if COOEE_NN
        else if (d == DEC_CW && s_deepcw) deepcw_rx_push(s_deepcw, buf, n);
#endif
        else if (d == DEC_CW) cw_rx_push(&s_cw, buf, n);
        else if (d == DEC_RTTY) {
            if (s_rtty) rtty_auto_push(s_rtty, buf, n);   /* also when muted: it finds the tones and polarity */
#if COOEE_NN
            if (s_rttynn) rttynn_rx_push(s_rttynn, buf, n);
#endif
        }
        else if (d == DEC_NAVTEX) navtex_rx_push(&s_navtex, buf, n);
        else if (d == DEC_NCDXF && s_ncdxf) ncdxf_rx_push(s_ncdxf, buf, n, t0, s_clock_set ? ncdxf_band_now() : -1);
        else if (d == DEC_WEFAX && s_wefax) wefax_rx_push(s_wefax, buf, n);
        else if (d == DEC_WSPR) wspr_rx_push(buf, n, t0);
        else if (d == DEC_HORUS && s_horus) horus_rx_push(s_horus, buf, n);
        else if (d == DEC_SSTV && s_sstv) sstv_rx_push(s_sstv, buf, n);
        else if (d == DEC_APRS && s_aprs) aprs_rx_push(s_aprs, buf, n);
        rd += n;
    }
}

static void stream_drain(void)
{
    stream_audio();
    if (s_siq_ring) {                                /* 32 kHz I/Q decoders */
        /* ITCM: CPU only, zero-wait. 256 samples (was 512 in the main loop): its other 1 KB went to the
         * stream task's stack; twice the reads a pass keep the same 8192 samples at most */
        __attribute__((section(".itcm_bss"))) static sonde_iq_sample_t sb[256];
        size_t k;
        for (int lim = 0; lim < 32; ++lim) {
            const uint32_t tl = atomic_load_explicit(&s_siq.tail, memory_order_relaxed);   /* the first sample's count */
            if ((k = sonde_iq_read(&s_siq, sb, 256)) == 0) break;
            if (s_wwv) {                             /* its time: the stamp less the samples since */
                uint32_t q, sh; int64_t su;
                do { q = s_siq_seq; sh = s_siq_sh; su = s_siq_su; } while (q != s_siq_seq || (q & 1u));
                wwv_rx_push(s_wwv, (const int16_t *)sb, k, (double)su - (double)(int32_t)(sh - tl) * 1000.0 / SONDE_IQ_FS_OUT);
            }
            if (s_rs41) rs41_rx_process(s_rs41, (const int16_t *)sb, k);
            if (s_imet) imet_rx_process(s_imet, (const int16_t *)sb, k);
            if (s_c50) c50_rx_process(s_c50, (const int16_t *)sb, k);
            if (s_pocsag) pocsag_rx_process(s_pocsag, (const int16_t *)sb, k);
            if (s_m17) m17_rx_process(s_m17, (const int16_t *)sb, k);
            if (s_ism) ism_rx_process(s_ism, (const int16_t *)sb, k);
            if (s_ais[0]) ais_rx_process(s_ais[0], (const int16_t *)sb, k);
        }
        if (s_siq2_ring && s_ais[1])                 /* AIS channel B */
            for (int lim = 0; lim < 32 && (k = sonde_iq_read(&s_siq2, sb, 256)) > 0; ++lim)
                ais_rx_process(s_ais[1], (const int16_t *)sb, k);
    }
    if ((s_mesh || s_ism) && s_wiq_ring) {           /* 160 kHz I/Q: drain the ring (102 ms deep) */
        __attribute__((section(".axisram"))) static int16_t wb[2 * 1024];
        size_t k;
        for (int lim = 0; lim < 24 && (k = wide_iq_read(&s_wiq, wb, 1024)) > 0; ++lim) {
            if (s_mesh) mesh_rx_process(s_mesh, wb, k);
            else ism_rx_process_wide(s_ism, wb, k);
        }
    }
}

/* the stream task (see s_iq_mx): drain the I/Q rings into their decoders every STREAM_POLL_MS. A
 * pass takes well under the 102 ms the shallowest ring (160 kHz) holds; it checks in with the watchdog */
static void stream_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* every 4 ms while a decoder or an I/Q ring runs; else every 50 ms */
        vTaskDelay(pdMS_TO_TICKS(s_siq_ring || s_wiq_ring || s_strm_dec != DEC_OFF ? STREAM_POLL_MS : 50u));
        while (s_strm_hang) vTaskDelay(pdMS_TO_TICKS(1000));   /* hangtest 3: no check-in, nothing held */
        wdg_kick();
        iq_lock();
        stream_drain();
        iq_unlock();
    }
}

static void ring_loss_report(void)
{
    const uint32_t a = s_dring_lost;
    const uint32_t b = s_siq_ring && s_siq_dec ? sonde_iq_take_overruns(&s_siq) : (s_siq_ring ? (void)sonde_iq_take_overruns(&s_siq), 0u : 0u), c = s_siq2_ring ? sonde_iq_take_overruns(&s_siq2) : 0u;
    const uint32_t d = s_wiq_ring ? wide_iq_take_overruns(&s_wiq) : 0u;
    s_dring_lost = 0;
    static uint32_t since;                               /* this window's start */
    const uint32_t now = board_millis(), from = since;
    since = now;
    if ((int32_t)(from - s_ring_from) < 0) return;      /* the window began before the 1 s after a start */
    const uint32_t e = msg_ring_take_lost(&s_dfr);
    if (a | b | c | d)
        rtt_printf("rings: samples lost in 5 s: decoder audio %lu, 32 kHz I/Q %lu (AIS B %lu), 160 kHz I/Q %lu\n",
                   (unsigned long)a, (unsigned long)b, (unsigned long)c, (unsigned long)d);
    if (e) rtt_printf("decoder results dropped in 5 s: %lu (the stream task's buffer was full)\n", (unsigned long)e);
}

static void ui_task(void *arg)
{
    (void)arg;
    bool tid = s_boot_tid; ft6x36_info_t ti = s_boot_ti;
    bool touch_awake = true;                          /* ft6x36_init at boot leaves it awake */
    uint32_t splash_at = s_boot_splash_at;
    bool splash = true;
    s_st.batt_pct = -1;
    s_st.now_ms = board_millis();
    s_st.utc_ms = utc_now_ms(); s_st.clock_set = s_clock_set;
    ui_init(&s_set, &s_st, &s_spec);
    memset(&s_hwv, 0, sizeof s_hwv);
    s_hwv.touch_ok = tid; s_hwv.touch_chip = ti.chip; s_hwv.load = -1.0f;
    ui_hw_attach(&s_hwv.hw);
    ui_rds_attach(rx_rds(&s_rx));                     /* WFM: the RDS view reads the decoder */
    clock_warning(s_set.decoder);                    /* ui_init() cleared what start_decoder() put up */

    uint32_t last_report = 0, last_spec = 0, last_status = 0, last_touch = 0, last_input = 0, last_batt = 0;
    uint32_t last_activity = board_millis(), wf_skip = 0, pwr_down_at = 0;
    bool lcd_off = false, pwr_prev = input_power_button(), pwr_down = false;
    touch_t tp = {0};
    button_t btn = {0}, btn_vol = {0}, btn_both = {0};
    for (;;) {
        uint32_t now_ms = board_millis();
        s_st.now_ms = now_ms;

        rds_clock_poll();

#if COOEE_NN
        deepcw_work();
#endif
        rtty_work();
        ncdxf_work();
        wwv_work();
        siq_spec_update(now_ms);
        rtc_drift_work(now_ms);
#if COOEE_NN
        rttynn_work();
#endif
        dfr_drain();                                     /* the I/Q decoders' results (the stream task) */
        if (s_m17 && s_st.decoder_busy != (m17_rx_busy(s_m17) != 0))
            s_st.decoder_busy = m17_rx_busy(s_m17) != 0;   /* "M17 *" while a transmission is in */
        if (s_ism && s_st.decoder_busy != ism_rx_busy(s_ism))
            s_st.decoder_busy = ism_rx_busy(s_ism);      /* "ISM *" while a pulse train is in */
        /* FT8/FT4 and WSPR: a slot ready -> the decode task; its results come back through s_decq */
        if (s_dec_job == JOB_IDLE && (dec_run() == DEC_FT8 || dec_run() == DEC_FT4) && ftx_rx_decode_pending()) dec_start(JOB_FTX);
        if (s_dec_job == JOB_IDLE && dec_run() == DEC_WSPR && wspr_rx_decode_pending()) dec_start(JOB_WSPR);
        {
            decq_msg_t m;
            while (xQueueReceive(s_decq, &m, 0) == pdTRUE) {
                if (m.kind == DQ_FTX) on_decode(&m.u.f, NULL);
                else if (m.kind == DQ_WSPR) on_wspr(&m.u.w, NULL);
                else if (m.kind == DQ_FTX_DONE) {
                    int32_t corr = ts_end_slot();
                    if (m.k >= TS_MIN_DECODES && ts_state() == TS_LOCKED && corr == 0) rtc_from_timesync();   /* locked on this slot */
                    s_st.decoder_busy = false;
                    ftx_rx_stats_t fst; ftx_rx_last_stats(&fst);
                    rtt_printf("-- %d decodes in %lu ms (%d passes%s), time sync %s, correction %+ld ms%s\n", m.k, (unsigned long)m.ms,
                               fst.passes, fst.over_budget ? ", budget ended it" : "",
                               ts_state() == TS_LOCKED ? "LOCKED" : ts_state() == TS_ACQUIRING ? "acquiring" : "unsynced",
                               (long)corr, fst.late_ms ? ", slot capture began late" : "");
                    if (fst.late_ms) rtt_printf("   (%d ms of silence at the slot's start)\n", fst.late_ms);
                } else {
                    s_st.decoder_busy = false;
                    rtt_printf("-- WSPR: %d decodes in %lu ms\n", m.k, (unsigned long)m.ms);
                }
            }
        }

        /* panorama (~10 fps; "WTF delay" skips waterfall rows): the pan task does the FFTs; the scale,
         * the waterfall row and the SNR are done here, with s_spec and the gains */
        const bool wide = zoom_wide(s_set.zoom) && !audio_scope() && s_scan.st != UI_SCAN_RUN;
        if (s_pan_busy && __atomic_load_n(&s_pan_done, __ATOMIC_ACQUIRE) && s_pan_job.kind == PAN_SCAN) {
            scan_take();                                  /* the monitor's scan: no spectrum */
            s_pan_busy = false;
        } else if (s_pan_busy && __atomic_load_n(&s_pan_done, __ATOMIC_ACQUIRE)) {
            const pan_job_t *j = &s_pan_job;
            float *const cols = s_pan_cols;
            if (j->kind == PAN_WIDE && s_wsw_stage == WS_DONE) s_wsw_stage = WS_IDLE;
            /* a view changed while the FFT ran: drop the frame (it belongs to the old view) */
            const bool same = j->zoom == s_set.zoom && (j->kind == PAN_AUDIO) == audio_scope() && (j->kind == PAN_WIDE) == wide;
            if (same) {
                s_spec.au_c0 = s_spec.au_c1 = 0;      /* all columns; audio_to_scale narrows it */
                if (j->kind == PAN_AUDIO) audio_to_scale(cols); else spec_to_dbm(cols);
                if (j->kind != PAN_AUDIO)                 /* DECODE > MONITOR; the bins' peaks where the I/Q band was the source */
                    ui_mon_frame(cols, j->kind == PAN_RF ? s_pan_pos : NULL, SPEC_COLS, j->centre_hz, j->hpc, j->lo_hz, board_millis());
                if (wf_skip++ >= s_set.wtf_delay) { spec_push(&s_spec, cols); wf_skip = 0; ui_spectrum_updated(); }
                if (j->kind != PAN_WIDE) s_st.snr_db = snr_from_columns(cols);   /* wide: the SNR is held, like the S-meter */
            }
            s_pan_busy = false;
        }
        /* while an FT8/FT4 decode runs (1.5-1.9 s in 15) the panorama pauses: with it running at 10 or
         * 5 fps the decodes fell by about 0.25 a slot (4 %) in 4 A/B runs on 40 m (2026-12-28, 600 slots,
         * the arms swapped once to rule out their order). WSPR has nearly 2 min to spare: the panorama
         * runs on. Knobs, touch, menus, the S-meter and the decode list stay live. One job at a time: the
         * snapshot buffer is also the wide sweep's first block. */
        if (!s_pan_busy && (s_dec_job == JOB_IDLE || s_dec_job == JOB_WSPR)) {
            if (s_scan.st == UI_SCAN_RUN) {              /* back to back: a batch, its FFTs, the next */
                if (s_wsw_stage == WS_DONE) pan_post(PAN_SCAN);
                else if (s_wsw_stage == WS_IDLE) scan_batch_start();
            } else if (wide) {
                if (s_wsw_stage == WS_DONE) pan_post(PAN_WIDE);
                else if (s_wsw_stage == WS_IDLE && now_ms - last_spec >= 100) { last_spec = now_ms; wide_start(); }
            } else if (now_ms - last_spec >= 100) {
                last_spec = now_ms;
                pan_post(audio_scope() ? PAN_AUDIO : narrow_view() ? PAN_NARROW : PAN_RF);
            }
        }

        /* status values */
        if (now_ms - last_status >= 250) {
            last_status = now_ms;
            if (s_sstv) {
                sstv_rx_status_t q;
                iq_lock(); sstv_rx_get_status(s_sstv, &q); iq_unlock();   /* the stream task runs it */
                char t[32];
                if (q.state == SSTV_RECEIVING) snprintf(t, sizeof t, "line %d of %d", q.line, q.height);
                else snprintf(t, sizeof t, "waiting for VIS/sync");
                ui_sstv_text(2, t);
                snprintf(t, sizeof t, "offset %+.0f Hz  sync %.0f%%", (double)q.foff_hz, (double)(q.sync_q * 100.0f));
                ui_sstv_text(3, t);
                snprintf(t, sizeof t, "slant %+.0f ppm", (double)q.clock_ppm);
                ui_sstv_text(4, t);
                snprintf(t, sizeof t, "pictures %lu", (unsigned long)q.images_complete);
                ui_sstv_text(7, t);
            }
            s_st.utc_ms = utc_now_ms(); s_st.clock_set = s_clock_set;
            s_st.sync_state = (int)ts_state();
            __disable_irq(); float lvl = rx_take_level_db(&s_rx); __enable_irq();
            if (!zoom_wide(s_set.zoom) && s_scan.st != UI_SCAN_RUN) s_st.smeter_dbm = smeter_dbm(lvl);   /* wide, scan: held (the level mixes all segments) */
            s_level_dbfs = lvl;
            /* overload protection: >0.05 % clipped samples in 250 ms, or 5 or more in the
             * last 2 s, -> -3 dB; recover +3 dB after 3 s with no clipping and the peak below
             * -12 dBFS (IQ peak tracked by the 5 s report). The 2 s count catches sparse
             * clipping: a field report (issue #7, 17.650 MHz, preamp on) clipped 13-135
             * samples per 5 s, never 40 in one 250 ms, and sat at full scale at IF gain 21. */
            {
                static uint32_t calm_since, clip_prev;
                static uint8_t clip_win[8], clip_wi;          /* clips per 250 ms, last 2 s */
                uint32_t clips = s_clip_count - clip_prev; clip_prev = s_clip_count;
                float pk = s_pk250; s_pk250 = 0.0f;
                if (rf_agc_on()) {
                    int was = s_rfagc.gain;
                    rf_agc_step(&s_rfagc, pk, clips > 40u ? clips : 0u, RF_AGC_TICK_MS);
                    if (s_rfagc.gain != was) apply_if_gain();
                    goto overload_done;
                }
                int old = s_backoff_db;
                clip_win[clip_wi] = (uint8_t)(clips > 255u ? 255u : clips); clip_wi = (clip_wi + 1u) & 7u;
                uint32_t win = 0;
                for (int k = 0; k < 8; k++) win += clip_win[k];
                if ((clips > 40u || win >= 5u) && eff_gain() > 0) {
                    s_backoff_db += 3; calm_since = now_ms;
                    memset(clip_win, 0, sizeof clip_win);     /* the next step needs new clipping */
                }
                else if (clips == 0 && pk <= 0.25f && s_backoff_db > 0) {
                    if (now_ms - calm_since > 3000u) { s_backoff_db -= 3; if (s_backoff_db < 0) s_backoff_db = 0; calm_since = now_ms; }
                } else if (clips || pk > 0.25f) calm_since = now_ms;   /* recover only with 12 dB headroom */
                if (s_backoff_db != old) {
                    retune(); apply_audio();
                    rtt_printf("overload: IF gain %d dB (set %u, back-off %d)\n", eff_gain(), s_set.rf_gain, s_backoff_db);
                }
                overload_done: ;
            }
            s_st.agc_gain_db = audio_proc_agc_db(&s_ap);
            s_st.squelch_open = audio_proc_open(&s_ap);
            s_st.stereo = s_set.mode == DM_WFM && rx_stereo_pilot(&s_rx);
            if (s_set.mode == DM_WFM && rds_synced(rx_rds(&s_rx))) {
                snprintf(s_st.rds_ps, sizeof s_st.rds_ps, "%s", rds_ps(rx_rds(&s_rx)));
                snprintf(s_st.rds_rt, sizeof s_st.rds_rt, "%s", rds_rt(rx_rds(&s_rx)));
            } else s_st.rds_ps[0] = s_st.rds_rt[0] = 0;
            s_st.dirty_settings = memcmp(&s_set, &s_saved, sizeof s_set) != 0;
            static const int TSM[DM_COUNT] = { 5, 1, 2, 4, 4, 3, 5 };
            int sm = (int)((s_st.smeter_dbm + 127.0f) / 94.0f * 30.0f);
            usb_cat_publish(s_set.freq_hz, TSM[s_set.mode], sm < 0 ? 0 : sm > 30 ? 30 : sm, s_set.volume * 4);
        }
        if ((int32_t)(now_ms - last_batt) >= 5000 || !last_batt) {    /* signed: last_batt may be 1 ms ahead (| 1u) */
            last_batt = now_ms | 1u;
            static batt_avg_t avg;
            uint16_t raw = battery_adc_read();
            s_st.batt_mv = raw == 0xffff ? 0 : batt_avg_push(&avg, battery_mv(raw));
            s_st.batt_pct = raw == 0xffff ? -1 : batt_pct_from_mv(s_st.batt_mv);
        }

        /* console + CAT requests */
        int rc; int32_t ra, ra2;
        while (usb_take_request(&rc, &ra, &ra2)) console_request(rc, ra, ra2);

        /* knobs (20 ms) */
        if (now_ms - last_input >= 20) {
            last_input = now_ms;
            int32_t d = input_take(&g_enc_tune), v = input_take(&g_enc_vol);
            int md, mv; mirror_knobs(&md, &mv); d += md; v += mv;          /* browser knobs */
            if (d || v) { do_action(ui_encoders((int)d, (int)v)); last_activity = now_ms; }
            int mk; bool ml;
            while (mirror_button(&mk, &ml)) { do_action(ui_knob_button(mk, ml ? UIB_LONG : UIB_SHORT)); last_activity = now_ms; }
            int wx, wy, wd;
            while (mirror_wheel(&wx, &wy, &wd)) { do_action(ui_wheel_at(wx, wy, wd)); last_activity = now_ms; }
            {   /* screen page: radio speaker off while the PC listens (ends when the page closes) */
                static bool spk_muted;
                bool m = mirror_speaker_muted();
                if (m != spk_muted) {
                    spk_muted = m; board_speaker(!m);
                    rtt_printf("speaker %s by the screen page\n", m ? "muted" : "on again");
                }
            }
            /* knob buttons: ADC ladder on PA1, 1 = tuning, 2 = volume, 3 = both (bench) */
            uint16_t kadc = knob_adc_read();
            int kc = knob_code(kadc);
            static int kc_prev; static bool both_seen;
            if (kc != kc_prev) { rtt_printf("knob: adc %u -> code %d\n", kadc, kc); kc_prev = kc; last_activity = now_ms; }
            if (kc == 3) both_seen = true;
            btn_event_t ev  = btn_update(&btn, kc == 1, now_ms);
            btn_event_t evv = btn_update(&btn_vol, kc == 2, now_ms);
            btn_event_t evb = btn_update(&btn_both, kc == 3, now_ms);
            if (both_seen) { ev = evv = BTN_NONE; if (kc == 0 && !btn.stable && !btn_vol.stable && !btn_both.stable) both_seen = false; }
            if (ev)  do_action(ui_knob_button(1, ev == BTN_SHORT ? UIB_SHORT : UIB_LONG));
            if (evv) do_action(ui_knob_button(2, evv == BTN_SHORT ? UIB_SHORT : UIB_LONG));
            if (evb == BTN_LONG) do_action(ui_knob_button(3, UIB_LONG));

            /* power button PC13 (high = pressed): hold 1.5 s = save + power off (stock:
             * long press until the display goes out); short press = display on/off.
             * The press time is kept as is, with a separate flag: it used to be stored
             * as now_ms | 1 (non-zero), which on an even millisecond is 1 ms in the
             * future, so now_ms - pwr_down_at wrapped to ~4e9 and a short press
             * powered the radio off at once, about half the time. */
            bool pwr = input_power_button();
            if (pwr && !pwr_prev) { pwr_down = true; pwr_down_at = now_ms; }
            if (pwr && pwr_down && now_ms - pwr_down_at >= 1500u) {
                rtt_printf("power: off (settings saved first)\n");
                save_settings("power off");
                lcd_backlight(0); ili9488_sleep(true);
                power_off_ar();                       /* AR on the speaker, then off */
                board_delay_ms(50);
                board_power_off();
            }
            if (!pwr && pwr_prev && pwr_down) {
                lcd_off = !lcd_off; pwr_down = false;
                screen_quiet(lcd_off);
                if (!lcd_off) { ui_splash_show(); splash = true; splash_at = now_ms; last_activity = now_ms; }
                lcd_backlight(lcd_off ? 0 : s_set.bright_max);
            }
            pwr_prev = pwr;
        }

        {   /* the browser page's "Sync time": its UTC, if it is a plausible date (2024..2100) */
            int64_t t;
            if (mirror_take_clock(&t)) {
                if (t >= 1704067200000LL && t < 4102444800000LL) set_clock_from(t, "the browser page");
                else rtt_printf("clock from the browser page refused: out of range\n");
            }
        }
        if (s_emi_req) {                               /* console "emi N" */
            const uint8_t n = (uint8_t)(s_emi_req & 0xffu), ch = (uint8_t)(n ^ s_emi);
            s_emi_req = 0; s_emi = n;
            if (ch & 6u) lcd_bus_set_div((uint8_t)((n >> 1) & 3u));
            /* bit 1 (touch hibernated): ft6x36_keep below */
            if (ch & 16u) ili9488_sleep((n & 16u) != 0);
            if (ch & 8u) gfx_panel_off((n & 8u) != 0);
            if ((ch & 24u) && !(n & 24u)) ui_full_redraw();
            if (ch & 32u) lcd_backlight((n & 32u) ? 0 : s_set.bright_max);
            if (ch & 192u) lcd_backlight_psc((n & 128u) ? 749u : (n & 64u) ? 2u : 187u);
            rtt_printf("emi %u: touch %s, SPI /%u, panel drawing %s, panel %s, backlight %s, PWM %s\n> ", n,
                       (n & 1u) ? "hibernated" : "on", 2u << ((n >> 1) & 3u), (n & 8u) ? "off" : "on",
                       (n & 16u) ? "asleep" : "awake", (n & 32u) ? "off" : "on",
                       (n & 128u) ? "250 Hz" : (n & 64u) ? "62.5 kHz (stock)" : "1 kHz");
        }

        /* the touch chip hibernated while the screen is off, touch is off (volume knob) or "emi 1":
         * it stops scanning the panel, a noise source on the low bands (PR #32); woken by a reset */
        if (ft6x36_keep(ui_touch_chip_on(lcd_off) && !(s_emi & 1u), &tid, &touch_awake, &ti))
            rtt_printf("touch chip %s\n", touch_awake ? (tid ? "awake" : "not answering") : "hibernated");

        /* touch (20 ms) */
        if ((tid || mirror_active()) && now_ms - last_touch >= 20) {
            last_touch = now_ms;
            int vx, vy; bool vdown;
            if (mirror_touch(&vx, &vy, &vdown)) {     /* browser: exact press/release, no debounce */
                if (vdown) last_activity = now_ms;
                if (lcd_off && vdown) {
                    lcd_off = false;
                    screen_quiet(false);
                    ui_splash_show(); splash = true; splash_at = now_ms;
                    lcd_backlight(s_set.bright_max);
                }
                else { ui_touch_second(false, 0, 0); do_action(ui_touch(vx, vy, vdown)); }
            }
            else if (tid && touch_awake) {            /* hibernated: screen off, touch off (volume knob), emi 1 */
                static int up_polls, held; static bool was_down;
                bool raw = ft6x36_poll(&tp);
                int tx = tp.x, ty = tp.y;                 /* MENU > Touch > Touch calibration */
                if (!ui_touch_raw()) ui_touch_map(&tx, &ty);
                /* MENU > Touch > Touch filter (from GALENA SDR by Selenium2106): a contact reaches the UI only
                 * once it has lasted 2 / 3 / 4 polls (40 / 60 / 80 ms); a shorter one is a ghost touch */
                const int need = s_set.touch_filter ? 1 + s_set.touch_filter : 0;
                if (raw) held++;
                else {
                    if (held > 0 && held < need && !was_down) rtt_printf("touch ignored: %d ms\n", held * 20);
                    held = 0;
                }
                const bool armed = raw && held >= need;
                up_polls = raw ? 0 : up_polls + 1;
                bool down = armed || (was_down && up_polls < 3);
                if (down) last_activity = now_ms;
                if (lcd_off && armed) {
                    lcd_off = false;
                    ui_splash_show(); splash = true; splash_at = now_ms;
                    lcd_backlight(s_set.bright_max);
                }
                else {
                    int x2 = tp.x2, y2 = tp.y2;           /* a second finger: two-finger gestures */
                    const bool two = armed && tp.points == 2;
                    if (two && !ui_touch_raw()) ui_touch_map(&x2, &y2);
                    ui_touch_second(two, x2, y2);
                    do_action(ui_touch(tx, ty, down));
                }
                if (armed && !was_down) rtt_printf("touch %d,%d (raw %d,%d)\n", tx, ty, tp.x, tp.y);
                was_down = down;
            }
        }

        /* HARD > Haptic: a tap on a button clicks and/or flashes (inverts) the screen */
        if (ui_take_haptic() && !lcd_off) {
            if (s_set.haptic & 1) s_click_i = 0;
            if (s_set.haptic & 2) { if (!s_flash_until) ili9488_invert(true); s_flash_until = (now_ms + 60u) | 1u; }
        }
        if (s_flash_until && (int32_t)(now_ms - s_flash_until) >= 0) { ili9488_invert(false); s_flash_until = 0; }

        /* backlight: dim after REDUCE TIME, off after SLEEP TIME if LCD SLEEP (stock VISUAL) */
        if (!lcd_off && !(s_emi & 32u)) {
            uint32_t idle_s = (now_ms - last_activity) / 1000u;
            uint8_t b = s_set.bright_max;
            if (s_set.reduce_time && idle_s >= s_set.reduce_time) b = settings_dim_level(&s_set);
            if (s_set.lcd_sleep && s_set.sleep_time && idle_s >= s_set.sleep_time) b = 0;
            static uint8_t b_prev = 255;
            if (b != b_prev) { lcd_backlight(b); b_prev = b; }
        }

        wdg_kick();
        apply_settings();
        monitor_sync();                                   /* DECODE > MONITOR on or off, SCAN */
        if (s_changed_at && (int32_t)(board_millis() - s_changed_at) >= (int32_t)SAVE_DELAY_MS) { s_changed_at = 0; if (memcmp(&s_set, &s_saved, sizeof s_set)) save_settings("auto"); }
        if (splash && board_millis() - splash_at >= SPLASH_MS) { splash = false; ui_splash_end(); }
        {   /* band plan from the browser page: read, write (kept in the FRAM) or reset */
            uint8_t *pb = mirror_plan_pending() ? malloc(MIRROR_PLAN_MAX) : NULL;   /* for the moment (D2 is nearly full) */
            int pn = 0, rq = pb ? mirror_plan_request(pb, &pn) : 0;
            if (rq) {
                bool ok = true;
                if (rq == 4 || rq == 5) {       /* the BAND memories: changed in s_set, saved with the settings */
                    if (rq == 5) {
                        ok = settings_mem_import(&s_set, pb, pn);
                        if (ok) { apply_settings(); ui_full_redraw(); }
                    }
                    pn = settings_mem_export(&s_set, pb);
                    mirror_mem_reply(ok, pb, pn);
                    rq = 0;
                }
            }
            if (rq) {
                bool ok = true;
                if (rq == 2) ok = band_plan_import(pb, pn);
                else if (rq == 3) band_plan_reset();
                if (ok && rq != 1) {
                    if (s_plan_save_ok && band_plan_save(fram_wr)) rtt_printf("band plan: saved\n");
                    else rtt_printf("band plan: not saved (FRAM area not ours or no FRAM)\n");
                }
                pn = band_plan_export(pb);
                mirror_plan_reply(ok, pb, pn);
            }
            free(pb);                     /* no heap: the request waits for the next pass */
        }
        if (mirror_poll()) {              /* the PC needs the whole screen: bring the panel up to date, */
            ui_draw();                    /* then redraw for the PC only (the panel does not flash) */
            gfx_mirror_only(true); ui_full_redraw(); gfx_mirror_only(false);
        }
        {   /* HW Status: fill at once when opened, then every second */
            bool sh = ui_hw_shown();
            if (sh && (!s_hwv.shown || now_ms - s_hwv.at >= 1000u)) { hw_fill(now_ms); ui_hw_updated(); }
            s_hwv.shown = sh;
        }
        ui_draw();

        if (board_millis() - last_report >= 5000) {
            last_report = board_millis();
            uint32_t blocks = s_isr_blocks; uint32_t cyc = s_isr_cycles;
            s_isr_blocks = 0; s_isr_cycles = 0;
            float load = blocks ? (float)cyc / blocks / ((float)clock_cpu_hz() * SAI_FRAMES / HAL_SAI_FS_HZ) * 100.0f : 0.0f;
            int32_t opk = s_out_peak; s_out_peak = 0;
            { char cb[160]; rtos_cpu_report(cb, sizeof cb, 5000u); rtt_printf("tasks: %s (interrupts within each)\n", cb); }
            ring_loss_report();
            rtt_printf("stat: SAI blocks %lu (expect %lu), DSP load %.1f%%, IQ peak %.1f dBFS, S %.0f dBm, SNR %.0f dB, AGC %.1f dB%s, out peak %.1f dBFS, underruns %lu, IF gain %d%s\n",
                       (unsigned long)blocks, (unsigned long)(5u * HAL_SAI_FS_HZ / SAI_FRAMES), (double)load,
                       (double)(20.0f * log10f(s_iq_peak + 1e-6f)), (double)s_st.smeter_dbm, (double)s_st.snr_db,
                       (double)audio_proc_agc_db(&s_ap), audio_proc_open(&s_ap) ? "" : " (squelched)",
                       (double)(20.0f * log10f((float)opk / 32768.0f + 1e-6f)), (unsigned long)s_aout.underruns,
                       eff_gain(), rf_agc_on() ? " (AGC)" : "");
            if (s_set.mode == DM_SAM)                   /* the carrier PLL: lock and offset (the bench's check) */
                rtt_printf("sam: %s, %s, carrier %+.1f Hz\n", ui_sam_name(s_set.sam_sb),
                           rx_sam_locked(&s_rx) ? "locked" : "not locked", (double)rx_sam_offset_hz(&s_rx));
            s_iq_peak = 0;
            if (mirror_active()) {
                static uint32_t mb0;
                uint32_t mb, mr, mw; mirror_stats(&mb, &mr, &mw);
                rtt_printf("screen mirror: %lu kB/s, %lu resyncs, %lu ms waiting for USB\n",
                           (unsigned long)((mb - mb0) / 5120u), (unsigned long)mr, (unsigned long)mw);
                mb0 = mb;
            }
            __disable_irq();
            iqstat_t q = s_iqs;
            s_iqs = (iqstat_t){ { 32767, 32767 }, { -32768, -32768 }, { 0, 0 }, { 0, 0 }, 0, 0 };
            __enable_irq();
            if (q.n && s_iq_log) {
                float dc[2], rms[2];
                for (int c = 0; c < 2; ++c) {
                    dc[c]  = (float)q.sum[c] / (float)q.n;
                    rms[c] = sqrtf((float)q.sq[c] / (float)q.n - dc[c] * dc[c]);
                }
                rtt_printf("iq: I min %ld max %ld dc %.0f rms %.0f | Q min %ld max %ld dc %.0f rms %.0f | full-scale %lu of %lu\n",
                           (long)q.mn[0], (long)q.mx[0], (double)dc[0], (double)rms[0],
                           (long)q.mn[1], (long)q.mx[1], (double)dc[1], (double)rms[1],
                           (unsigned long)q.full, (unsigned long)(2u * q.n));
            }
            if (s_horus) {
                horus_rx_status_t hs;
                iq_lock(); horus_rx_get_status(s_horus, &hs); iq_unlock();   /* the stream task runs it */
                rtt_printf("horus: 4FSK tones %.0f %.0f %.0f %.0f Hz SNR %.1f dB | RTTY tones %.0f %.0f SNR %.1f dB | packets %lu, CRC fail %lu, sync %lu\n",
                           (double)hs.bin_tone_hz[0], (double)hs.bin_tone_hz[1], (double)hs.bin_tone_hz[2], (double)hs.bin_tone_hz[3],
                           (double)hs.bin_snr_db, (double)hs.rtty_tone_hz[0], (double)hs.rtty_tone_hz[1], (double)hs.rtty_snr_db,
                           (unsigned long)hs.packets, (unsigned long)hs.crc_fail, (unsigned long)hs.uw_hits);
            }
#if COOEE_NN
            if (s_deepcw) {
                deepcw_rx_status_t st; deepcw_rx_get_status(s_deepcw, &st);
                rtt_printf("CW-DEEP: %s %.1f Hz, SNR %.1f dB, pending %.1f s, runs %lu, commits %lu, CPU %.1f%%\n",
                           st.locked ? "locked" : "searching", (double)st.pitch_hz, (double)st.snr_db, (double)st.pending_s,
                           (unsigned long)st.runs, (unsigned long)st.commits,
                           (double)((float)s_deepcw_cyc / ((float)clock_cpu_hz() * 5.0f) * 100.0f));
                s_deepcw_cyc = 0;
            }
            if (s_rttynn) {
                rttynn_rx_status_t st; rttynn_rx_get_status(s_rttynn, &st);
                rtt_printf("RTTY-DEEP: %s, runs %lu, codes %lu, unsure %lu, overruns %lu, noise %.3g, CPU %.1f%%\n",
                           st.active ? "text" : "quiet", (unsigned long)st.runs, (unsigned long)st.chars, (unsigned long)st.dropped,
                           (unsigned long)st.overruns, (double)st.noise,
                           (double)((float)s_rttynn_cyc / ((float)clock_cpu_hz() * 5.0f) * 100.0f));
                s_rttynn_cyc = 0;
            }
#endif
            iq_lock();                                   /* the stream task runs the decoders below */
            if (s_rs41) {
                rs41_stats_t st; rs41_rx_get_stats(s_rs41, &st);
                rtt_printf("sonde: %s, offset %+.0f Hz, headers %lu, frames ok %lu bad %lu, ring overruns %lu, clipped %lu\n",
                           rs41_rx_locked(s_rs41) ? "LOCKED" : "searching", (double)rs41_rx_freq_offset_hz(s_rs41),
                           (unsigned long)st.syncs, (unsigned long)st.frames_ok, (unsigned long)st.frames_bad,
                           (unsigned long)sonde_iq_take_overruns(&s_siq), (unsigned long)sonde_iq_take_clipped(&s_siq));
            }
            if (s_imet) {
                imet_stats_t st; imet_rx_get_stats(s_imet, &st);
                rtt_printf("sonde iMet: bytes %lu, framing errors %lu, PTU %lu, GPS %lu, CRC fail %lu, ring overruns %lu\n",
                           (unsigned long)st.bytes, (unsigned long)st.framing_errors, (unsigned long)st.ptu, (unsigned long)st.gps,
                           (unsigned long)st.crc_fail, (unsigned long)sonde_iq_take_overruns(&s_siq));
            }
            if (s_c50) {
                c50_stats_t st; c50_rx_get_stats(s_c50, &st);
                rtt_printf("sonde C50: bytes %lu, framing errors %lu, packets %lu, check fail %lu, ring overruns %lu\n",
                           (unsigned long)st.bytes, (unsigned long)st.framing_errors, (unsigned long)st.packets,
                           (unsigned long)st.check_fail, (unsigned long)sonde_iq_take_overruns(&s_siq));
            }
            if (s_mesh) {
                lora_rx_stats_t q; lora_rx_get_stats(mesh_rx_phy(s_mesh), &q);
                rtt_printf("mesh: detects %lu, syncs %lu, headers ok %lu bad %lu, crc ok %lu bad %lu, ring overruns %lu\n",
                           (unsigned long)q.detects, (unsigned long)q.syncs, (unsigned long)q.hdr_ok, (unsigned long)q.hdr_bad,
                           (unsigned long)q.crc_ok, (unsigned long)q.crc_bad, (unsigned long)wide_iq_take_overruns(&s_wiq));
            }
            if (s_ais[0] && s_ais[1]) {
                ais_stats_t a, b; ais_rx_get_stats(s_ais[0], &a); ais_rx_get_stats(s_ais[1], &b);
                rtt_printf("ais: A %lu msgs (crc fail %lu), B %lu msgs (crc fail %lu), ring overruns %lu/%lu\n",
                           (unsigned long)a.frames_ok, (unsigned long)a.crc_fail, (unsigned long)b.frames_ok,
                           (unsigned long)b.crc_fail, (unsigned long)sonde_iq_take_overruns(&s_siq),
                           (unsigned long)sonde_iq_take_overruns(&s_siq2));
            }
            if (s_pocsag) {
                pocsag_stats_t st; pocsag_rx_get_stats(s_pocsag, &st);
                int r = pocsag_rx_locked(s_pocsag);
                rtt_printf("pocsag: %s%s, offset %+.0f Hz, syncs %lu, batches %lu, codewords ok %lu fixed %lu bad %lu, messages %lu, ring overruns %lu\n",
                           r ? "SYNC " : "searching", r ? (r == 512 ? "512" : r == 1200 ? "1200" : "2400") : "",
                           (double)pocsag_rx_freq_offset_hz(s_pocsag), (unsigned long)st.syncs, (unsigned long)st.batches,
                           (unsigned long)st.cw_ok, (unsigned long)st.cw_corrected, (unsigned long)st.cw_bad,
                           (unsigned long)st.messages, (unsigned long)sonde_iq_take_overruns(&s_siq));
            }
            if (s_m17) {
                m17_stats_t st; m17_rx_get_stats(s_m17, &st);
                rtt_printf("m17: %s, offset %+.0f Hz, syncs %lu, LSF ok %lu bad %lu, stream frames %lu (LICH ok %lu bad %lu), "
                           "packet frames %lu, packets ok %lu bad %lu, ring overruns %lu\n",
                           m17_rx_busy(s_m17) ? "RECEIVING" : "searching", (double)m17_rx_freq_offset_hz(s_m17),
                           (unsigned long)st.syncs, (unsigned long)st.lsf_ok, (unsigned long)st.lsf_bad,
                           (unsigned long)st.stream_frames, (unsigned long)st.lich_ok, (unsigned long)st.lich_bad,
                           (unsigned long)st.packet_frames, (unsigned long)st.packets_ok, (unsigned long)st.packets_bad,
                           (unsigned long)sonde_iq_take_overruns(&s_siq));
                m17_voice_t *const mv = s_m17v;
                if (mv && st.stream_frames) {
                    m17_voice_stats_t vs; m17_voice_get_stats(mv, &vs);
                    rtt_printf("m17 voice: frames %lu, Codec 2 frames %lu, muted (FEC) %lu, dropped %lu + %lu samples, underruns %lu, "
                               "stack %lu of %lu\n",
                               (unsigned long)vs.frames, (unsigned long)vs.codec_frames, (unsigned long)vs.frames_muted,
                               (unsigned long)vs.frames_dropped, (unsigned long)vs.pcm_dropped, (unsigned long)vs.underruns,
                               (unsigned long)(s_m17v_task ? M17V_STACK - uxTaskGetStackHighWaterMark(s_m17v_task) * sizeof(StackType_t) : 0),
                               (unsigned long)M17V_STACK);
                }
            }
            iq_unlock();
            if (g_usb_audio) {
                uint32_t iu, io, au, ao; bool ion, aon;
                usb_audio_stats(&iu, &io, &au, &ao, &ion, &aon);
                rtt_printf("usb audio: I/Q %s (under %lu over %lu), audio %s (under %lu over %lu)\n", ion ? "streaming" : "idle",
                           (unsigned long)iu, (unsigned long)io, aon ? "streaming" : "idle", (unsigned long)au, (unsigned long)ao);
            }
            static uint32_t nb;
            if ((nb++ % 12) == 0) rtt_printf("battery: raw %u (%lu mV)\n", battery_adc_read(), (unsigned long)battery_mv(battery_adc_read()));
        }
        /* nothing left this pass: wait for the next tick (1 ms), as the bare-metal loop's __WFI woke at the
         * latest on SysTick. Meanwhile the decode task runs, or the idle task sleeps the core (__WFI). */
        /* while a decode runs, every 5 ms: input is polled every 20 ms and the I/Q rings hold 100 ms or
         * more, and the decode task gets the per-pass overhead (about 10 % of the CPU at 1 ms) */
        vTaskDelay(s_dec_job != JOB_IDLE ? 5 : 1);
    }
}
