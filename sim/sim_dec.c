/* sim_dec.c: the simulator's decoders (see sim_dec.h).
 *
 * The glue below is app/main.c's (the FreeRTOS port), with the same function names: start_decoder(),
 * the on_xxx() callbacks, the xxx_start() and xxx_stop() pairs and the xxx_work() info strips. What
 * the radio does with hardware is left out: the RTC, the watchdog, the interrupt masks
 * (here the decoder thread owns the taps), the HamNoise hand-back and the RDS clock (the
 * computer's clock is already set). The radio's tasks are one thread here: it feeds the decoders
 * and runs the FT8/FT4 and WSPR decodes itself, so a decoder change waits for a decode to end
 * rather than aborting it (the port's dec_quiesce and WSPR abort). */
#include "sim_dec.h"
#include "rx_chain.h"
#include "spec_fft.h"
#include "ftx_rx.h"
#include "dec_scratch.h"
#include "cw_rx.h"
#include "rtty_auto.h"
#include "navtex_rx.h"
#include "ncdxf.h"
#include "wwv_rx.h"
#include "wefax_rx.h"
#include "wspr_rx.h"
#include "geo.h"
#include "sonde_iq.h"
#include "rs41_rx.h"
#include "imet_rx.h"
#include "c50_rx.h"
#include "pocsag_rx.h"
#include "m17_rx.h"
#include "m17_voice.h"
#include "sim_radio.h"
#include "ism_rx.h"
#include "sstv_rx.h"
#include "aprs_rx.h"
#include "ais_rx.h"
#include "wide_iq.h"
#include "mesh_rx.h"
#include "horus_rx.h"
#include "ft8_timesync.h"
#include "utc_clock.h"
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- the UI lock, and the UI calls the glue makes, each under it ---- */
static pthread_mutex_t s_ui;
void sim_ui_lock(void) { pthread_mutex_lock(&s_ui); }
void sim_ui_unlock(void) { pthread_mutex_unlock(&s_ui); }
#define LOCKED(call) do { sim_ui_lock(); call; sim_ui_unlock(); } while (0)
static void L_ui_decode_line(const char *l) { LOCKED(ui_decode_line(l)); }
static void L_ui_decode_line_replace(const char *k, const char *l) { LOCKED(ui_decode_line_replace(k, l)); }
static void L_ui_decode_text(const char *t) { LOCKED(ui_decode_text(t)); }
static void L_ui_clear_decodes(void) { LOCKED(ui_clear_decodes()); }
static void L_ui_spot_store(bool on) { LOCKED(ui_spot_store(on)); }
static void L_ui_wspr_spot(const char *t, float snr, int64_t ms) { LOCKED(ui_wspr_spot(t, snr, ms)); }
static void L_ui_ft8_spot(const char *t, float snr, int64_t ms) { LOCKED(ui_ft8_spot(t, snr, ms)); }
static void L_ui_sstv_attach(const uint16_t *img) { LOCKED(ui_sstv_attach(img)); }
static void L_ui_sstv_rows(int r0, int r1) { LOCKED(ui_sstv_rows(r0, r1)); }
static void L_ui_sstv_text(int l, const char *t) { LOCKED(ui_sstv_text(l, t)); }
static void L_ui_geo_set(double lat, double lon) { LOCKED(ui_geo_set(lat, lon)); }
static void L_ui_geo_clear(void) { LOCKED(ui_geo_clear()); }
#define ui_decode_line L_ui_decode_line
#define ui_decode_line_replace L_ui_decode_line_replace
#define ui_decode_text L_ui_decode_text
#define ui_clear_decodes L_ui_clear_decodes
#define ui_spot_store L_ui_spot_store
#define ui_wspr_spot L_ui_wspr_spot
#define ui_ft8_spot L_ui_ft8_spot
#define ui_sstv_attach L_ui_sstv_attach
#define ui_sstv_rows L_ui_sstv_rows
#define ui_sstv_text L_ui_sstv_text
#define ui_geo_set L_ui_geo_set
#define ui_geo_clear L_ui_geo_clear

/* ---- what the firmware's glue calls, here ---- */
#define rtt_printf printf
#define NVIC_DisableIRQ(x) ((void)0)
#define NVIC_EnableIRQ(x) ((void)0)
static uint32_t board_millis(void)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}
static bool rtc_write_ms(int64_t t) { (void)t; return false; }   /* no RTC */

static settings_t s_set, s_hw;
static bool s_hw_valid;
static ui_status_t *s_stp;
static spec_t *s_specp;
#define s_st (*s_stp)
#define s_spec (*s_specp)
static uint32_t s_real_lo;
static bool s_clock_set = true;              /* the computer's clock */

/* app/main.c's decoders and taps */
static cw_rx_t s_cw;
static navtex_rx_t s_navtex;
static wwv_rx_t *s_wwv;
static uint32_t s_siq_sh;
static int64_t s_siq_su;
static ncdxf_rx_t *s_ncdxf;
static rtty_auto_t *s_rtty;
static sonde_iq_t s_siq;
static pocsag_rx_t *s_pocsag;
static m17_rx_t *s_m17;
/* M17 voice: the decoder thread decodes into it, the main loop's audio reads it (s_m17v_lock) */
static m17_voice_t *s_m17v;
static pthread_mutex_t s_m17v_lock = PTHREAD_MUTEX_INITIALIZER;
static ism_rx_t *s_ism;
static sstv_rx_t *s_sstv;
static wefax_rx_t *s_wefax;
static aprs_rx_t *s_aprs;
static uint16_t *s_sstv_img;
static int s_sstv_w = UI_SSTV_W, s_sstv_h = UI_SSTV_H;
static sonde_iq_sample_t *s_siq_ring;
static sonde_iq_t s_siq2;
static sonde_iq_sample_t *s_siq2_ring;
static ais_rx_t *s_ais[2];
static wide_iq_t s_wiq;
static wide_iq_sample_t *s_wiq_ring;
static mesh_rx_t *s_mesh;
#define WIQ_RING WIDE_IQ_RING_DEFAULT
#define AIS_SPLIT_HZ 25000                   /* dial 162.000: A 161.975, B 162.025 */
#define AIS_NAMES 48
typedef struct { uint32_t mmsi; char name[35]; } ais_name_t;
static ais_name_t *s_ais_names;
static unsigned s_ais_next;
static rs41_rx_t *s_rs41;
static imet_rx_t *s_imet;
static c50_rx_t *s_c50;
static horus_rx_t *s_horus;
#define SIQ_RING 8192u

static bool s_mon, s_hw_mon;                 /* DECODE > MONITOR holds its rows: no decoder (app/main.c s_mon_rows) */
static int dec_run(void) { return zoom_wide(s_set.zoom) || s_mon ? DEC_OFF : s_set.decoder; }

/* A decoder could not get its memory: say so in the log and on the decode lines (as app/main.c) */
static void dec_failed(const char *name)
{
    char b[64];
    rtt_printf("decoder: %s start failed (heap)\n", name);
    snprintf(b, sizeof b, "%s cannot start: not enough memory", name);
    ui_decode_line(b);
}

static void siq_set_shifts(void)
{
    float base = (float)((int64_t)s_set.freq_hz - (int64_t)s_real_lo);
    float split = dec_run() == DEC_AIS ? (float)AIS_SPLIT_HZ : 0.0f;
    sonde_iq_set_shift(&s_siq, base - split);
    sonde_iq_set_shift(&s_siq2, base + split);
    wide_iq_set_shift(&s_wiq, base);
}

static void rtty_guides(void)
{
    int g[2] = { -1, -1 };
    if (s_st.audio_scope && s_set.decoder == DEC_RTTY && s_rtty) {
        rtty_auto_status_t st; rtty_auto_get_status(s_rtty, &st);
        if (st.locked && st.shift_hz > 0) {
            const float ahpc = SPEC_AUD_SPAN_HZ / SPEC_COLS, lo = st.centre_hz - 0.5f * st.shift_hz, hi = st.centre_hz + 0.5f * st.shift_hz;
            const float f[2] = { st.reversed ? hi : lo, st.reversed ? lo : hi };
            for (int k = 0; k < 2; ++k) { int x = (int)lroundf(f[k] / ahpc); g[k] = x >= 0 && x < SPEC_COLS ? x : -1; }
        }
    }
    s_spec.guide_x[0] = g[0]; s_spec.guide_x[1] = g[1];
}

/* ---- the callbacks (app/main.c) ---- */
static void on_text(const char *t, void *u) { (void)u; ui_decode_text(t); rtt_printf("%s", t); fflush(stdout); }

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

static int ncdxf_band_now(void)
{
    const int m = s_set.mode;
    if (m != DM_CW && m != DM_USB) return -1;
    return ncdxf_band(s_set.freq_hz, s_set.bw_lo[m], s_set.bw_hi[m]);
}

static void on_ncdxf(int band, int beacon, int dashes, float snr_db, void *u)
{
    (void)u;
    const ncdxf_beacon_t *b = &ncdxf_beacons[beacon];
    static const char *const DASH_W[5] = { "--", "100W", "10W", "1W", "0.1W" };
    int64_t t = utc_now_ms() - 1000;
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
    if (dashes > 0) {
        ui_decode_line(line);
        char spot[32];
        snprintf(spot, sizeof spot, "%s %.4s %.0f", b->call, b->grid, (double)snr_db);
        ui_wspr_spot(spot, snr_db, t);
    }
}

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
    sim_ui_lock();
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); ui_decode_line(l3);
    if (f->have_pos) ui_geo_set(f->lat, f->lon);
    sim_ui_unlock();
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
    sim_ui_lock();
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); if (l3[0]) ui_decode_line(l3);
    if (f->fix) ui_geo_set(f->lat, f->lon);
    sim_ui_unlock();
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
    sim_ui_lock();
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); if (l3[0]) ui_decode_line(l3);
    if (f->have_pos) ui_geo_set(f->lat, f->lon);
    sim_ui_unlock();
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
    sim_ui_lock();
    ui_clear_decodes();
    ui_decode_line(l1); ui_decode_line(l2); ui_decode_line(l3);
    if (pos) ui_geo_set(p->lat, p->lon);
    sim_ui_unlock();
    rtt_printf("HORUS %s %s seq %lu %02d:%02d:%02d %.5f %.5f %.0fm snr%.1fdB off%+.0fHz fec%d%s\n",
               fmt, id, (unsigned long)p->seq, p->hour, p->min, p->sec, pos ? p->lat : 0.0, pos ? p->lon : 0.0,
               isnan(p->alt_m) ? 0.0 : (double)p->alt_m, (double)p->snr_db, (double)p->foff_hz,
               p->fec_corrected, p->crc_ok ? "" : " CRC BAD");
    if (p->fmt == HORUS_FMT_RTTY) rtt_printf("  $$%s\n", p->text);
}

static void horus_stop(void) { horus_rx_destroy(s_horus); s_horus = NULL; }

static bool horus_start(void)
{
    horus_stop();
    horus_rx_cfg_t c; horus_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    s_horus = horus_rx_create(&c, on_horus, NULL);
    return s_horus != NULL;
}

static void siq_stop(void)
{
    if (!s_siq_ring && !s_siq2_ring) return;
    sonde_iq_enable(&s_siq, 0);
    sonde_iq_attach(&s_siq, NULL, 0);
    sonde_iq_enable(&s_siq2, 0);
    sonde_iq_attach(&s_siq2, NULL, 0);
    free(s_siq_ring); s_siq_ring = NULL;
    free(s_siq2_ring); s_siq2_ring = NULL;
}

/* the decoders' tap (the narrow views have their own in sim_rx.c) */
static bool siq_start(bool two)
{
    siq_stop();
    s_siq_ring = malloc(SIQ_RING * sizeof *s_siq_ring);
    if (two) s_siq2_ring = malloc(SIQ_RING * sizeof *s_siq2_ring);
    if (!s_siq_ring || (two && !s_siq2_ring)) { siq_stop(); return false; }
    sonde_iq_attach(&s_siq, s_siq_ring, SIQ_RING);
    sonde_iq_flush(&s_siq);
    sonde_iq_enable(&s_siq, 1);
    if (two) {
        sonde_iq_attach(&s_siq2, s_siq2_ring, SIQ_RING);
        sonde_iq_flush(&s_siq2);
        sonde_iq_enable(&s_siq2, 1);
    }
    siq_set_shifts();
    return true;
}

static uint32_t s_rtty_gen;
static bool s_rtty_rev;
static void rtty_work(void)
{
    if (s_set.decoder != DEC_RTTY || !s_rtty) return;
    rtty_guides();
    rtty_auto_status_t st; rtty_auto_get_status(s_rtty, &st);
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
}

static void sonde_stop(void)
{
    rs41_rx_destroy(s_rs41); s_rs41 = NULL;
    imet_rx_destroy(s_imet); s_imet = NULL;
    c50_rx_destroy(s_c50); s_c50 = NULL;
    pocsag_rx_destroy(s_pocsag); s_pocsag = NULL;
    m17_rx_destroy(s_m17); s_m17 = NULL; s_st.decoder_busy = false;
    pthread_mutex_lock(&s_m17v_lock);                /* the audio lets go first (app/main.c m17_voice_stop) */
    m17_voice_t *const v = s_m17v; s_m17v = NULL;
    pthread_mutex_unlock(&s_m17v_lock);
    m17_voice_destroy(v);
    ism_rx_destroy(s_ism); s_ism = NULL;
    for (int i = 0; i < 2; ++i) { ais_rx_destroy(s_ais[i]); s_ais[i] = NULL; }
    free(s_ais_names); s_ais_names = NULL;
    free(s_wwv); s_wwv = NULL;
    siq_stop();
}

static bool sonde_start(void)
{
    sonde_stop();
    bool ok;
    if (s_set.sonde_type == SONDE_IMET4) ok = (s_imet = imet_rx_create((float)SONDE_IQ_FS_OUT, on_imet, NULL)) != NULL;
    else if (s_set.sonde_type == SONDE_C50) ok = (s_c50 = c50_rx_create((float)SONDE_IQ_FS_OUT, on_c50, NULL)) != NULL;
    else ok = (s_rs41 = rs41_rx_create((float)SONDE_IQ_FS_OUT, on_rs41, NULL)) != NULL;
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

static void sstv_on_start(const sstv_image_info_t *in, void *u)
{
    (void)u;
    sim_ui_lock();
    s_sstv_w = in->width > 0 ? in->width : UI_SSTV_W;
    s_sstv_h = in->height > 0 ? in->height : UI_SSTV_H;
    memset(s_sstv_img, 0, UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img);
    ui_sstv_rows(0, UI_SSTV_H);
    char t[32]; snprintf(t, sizeof t, "SSTV %s", in->name);
    ui_sstv_text(0, t);
    ui_sstv_text(5, "");
    sim_ui_unlock();
    rtt_printf("SSTV start: %s %dx%d (sent %d wide), VIS %d, offset %+.0f Hz\n", in->name, in->width, in->height,
               in->native_width, in->vis, (double)in->foff_hz);
}

static void sstv_on_line(int line, int width, const uint8_t *rgb, void *u)
{
    (void)u;
    int row = s_sstv_h > UI_SSTV_H ? line * UI_SSTV_H / s_sstv_h : line;
    if (row < 0 || row >= UI_SSTV_H || width <= 0) return;
    sim_ui_lock();
    uint16_t *d = s_sstv_img + (size_t)row * UI_SSTV_W;
    for (int x = 0; x < UI_SSTV_W; ++x) {
        const uint8_t *p = rgb + 3 * (x * width / UI_SSTV_W);
        d[x] = (uint16_t)(((p[0] & 0xf8) << 8) | ((p[1] & 0xfc) << 3) | (p[2] >> 3));
    }
    ui_sstv_rows(row, row + 1);
    sim_ui_unlock();
}

static void sstv_on_end(bool complete, int lines, void *u)
{
    (void)u;
    char t[32]; snprintf(t, sizeof t, "%s, %d lines", complete ? "complete" : "stopped", lines);
    ui_sstv_text(5, t);
    rtt_printf("SSTV %s after %d lines\n", complete ? "complete" : "aborted", lines);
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
    return true;
}

/* the status panel, every 250 ms (app/main.c's main loop) */
static void sstv_status(void)
{
    if (!s_sstv) return;
    sstv_rx_status_t q; sstv_rx_get_status(s_sstv, &q);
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

#define WF_LINES_PER_ROW (3.14159265f * 576.0f / (float)UI_SSTV_W)
static float s_wf_acc[UI_SSTV_W];
static int s_wf_n, s_wf_row, s_wf_rows_done;
static uint32_t s_wf_lines;

static void wefax_row_out(void)
{
    if (!s_wf_n) return;
    int row = s_wf_rows_done;
    if (row >= UI_SSTV_H) {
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
    if (s_wf_rows_done++ >= UI_SSTV_H) ui_sstv_rows(0, UI_SSTV_H);
    else ui_sstv_rows(row, row + 1);
}

static void wefax_clear(void)
{
    memset(s_sstv_img, 0xff, UI_SSTV_W * UI_SSTV_H * sizeof *s_sstv_img);
    memset(s_wf_acc, 0, sizeof s_wf_acc);
    s_wf_n = 0; s_wf_row = 0; s_wf_rows_done = 0; s_wf_lines = 0;
    ui_sstv_rows(0, UI_SSTV_H);
}

static void wefax_on_start(int ioc, void *u)
{
    (void)u;
    sim_ui_lock();
    wefax_clear();
    ui_sstv_text(0, ioc ? "WEFAX chart (start tone)" : "WEFAX chart (phasing)");
    ui_sstv_text(1, ioc ? "start tone, then phasing" : "phasing");
    ui_sstv_text(2, ioc == 288 ? "IOC 288: drawn as 576" : "");
    ui_sstv_text(5, "");
    sim_ui_unlock();
    rtt_printf("WEFAX: new chart (%s)\n", ioc ? (ioc == 576 ? "start tone, IOC 576" : "start tone, IOC 288") : "phasing");
}

static void wefax_on_line(const uint8_t *px, int width, void *u)
{
    (void)u;
    if (width != UI_SSTV_W) return;
    sim_ui_lock();
    int row = (int)((float)s_wf_lines / WF_LINES_PER_ROW);
    if (row != s_wf_row) { wefax_row_out(); s_wf_row = row; }
    for (int x = 0; x < UI_SSTV_W; ++x) s_wf_acc[x] += px[x];
    s_wf_n++;
    s_wf_lines++;
    if (s_wf_lines % 20u == 0) {
        wefax_rx_status_t st; wefax_rx_get_status(s_wefax, &st);
        char t[32]; snprintf(t, sizeof t, "%s, line %lu", wefax_state_name(st.state), (unsigned long)s_wf_lines);
        ui_sstv_text(1, t);
    }
    sim_ui_unlock();
}

static void wefax_on_end(void *u)
{
    (void)u;
    sim_ui_lock();
    wefax_row_out();
    char t[32]; snprintf(t, sizeof t, "complete, %lu lines", (unsigned long)s_wf_lines);
    ui_sstv_text(1, "done: waiting for the next");
    ui_sstv_text(5, t);
    sim_ui_unlock();
    rtt_printf("WEFAX: stop tone after %lu lines\n", (unsigned long)s_wf_lines);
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
    return true;
}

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
}

static void aprs_stop(void) { aprs_rx_destroy(s_aprs); s_aprs = NULL; }

static bool aprs_start(void)
{
    aprs_stop();
    aprs_rx_cfg_t c; aprs_rx_default_cfg(&c);
    c.sample_rate = RX_FS_OUT;
    s_aprs = aprs_rx_create(&c, on_aprs, NULL);
    return s_aprs != NULL;
}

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

static bool ais_start(void)
{
    sonde_stop();
    s_ais_names = calloc(AIS_NAMES, sizeof *s_ais_names);
    s_ais[0] = ais_rx_create((float)SONDE_IQ_FS_OUT, 'A', on_ais, NULL);
    s_ais[1] = ais_rx_create((float)SONDE_IQ_FS_OUT, 'B', on_ais, NULL);
    if (!s_ais_names || !s_ais[0] || !s_ais[1] || !siq_start(true)) { sonde_stop(); return false; }
    return true;
}

static void on_mesh(const mesh_pkt_t *p, void *u)
{
    (void)u;
    rtt_printf("MESH %s (SF%d BW%d snr %.1f dB cfo %+.0f Hz)\n", p->summary, p->sf, p->bw_hz / 1000,
               (double)p->snr_db, (double)p->cfo_hz);
    if (p->undecodable) return;
    char line[96], where[24] = "";
    double hl, ho;
    if (p->has_pos && s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho)) {
        geo_look_t g = geo_look(hl, ho, 0.0, p->lat, p->lon, 0.0);
        snprintf(where, sizeof where, " %.1fkm %03.0f", g.dist_km, g.bearing_deg);
    }
    if (p->decrypted && p->text[0]) {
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

static void mesh_stop(void)
{
    if (s_wiq_ring) {
        wide_iq_enable(&s_wiq, 0);
        wide_iq_attach(&s_wiq, NULL, 0);
    }
    mesh_rx_destroy(s_mesh); s_mesh = NULL;
    free(s_wiq_ring); s_wiq_ring = NULL;
}

static bool mesh_start(void)
{
    mesh_stop();
    mesh_rx_cfg_t c; mesh_rx_default_cfg(&c);
    c.phy.chan_hz = 0.0f;
    s_wiq_ring = malloc(WIQ_RING * sizeof *s_wiq_ring);
    s_mesh = s_wiq_ring ? mesh_rx_create(&c, on_mesh, NULL) : NULL;
    if (!s_mesh) { mesh_stop(); return false; }
    wide_iq_attach(&s_wiq, s_wiq_ring, WIQ_RING);
    wide_iq_flush(&s_wiq);
    wide_iq_enable(&s_wiq, 1);
    siq_set_shifts();
    return true;
}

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
    rtt_printf("M17%s, offset %+.0f Hz\n", b, (double)e->freq_offset_hz);
}

/* the receiver's events: a stream mutes the FM audio for its voice until it ends (as app/main.c) */
static void m17_rx_event(const m17_event_t *e, void *u)
{
    m17_voice_t *const v = u;
    if (v && e->kind == M17_EV_STREAM) m17_voice_begin(v);
    if (v && e->kind == M17_EV_STREAM_END) m17_voice_end(v);
    on_m17(e, NULL);
}
static void m17_rx_voice(const uint8_t payload[16], uint8_t data_type, float ber, void *u)
{
    m17_voice_frame((m17_voice_t *)u, payload, data_type, ber);
}

static bool m17_start(void)
{
    sonde_stop();
    m17_voice_t *v = m17_voice_create();             /* without it (heap): callsigns and packets only */
    s_m17 = m17_rx_create((float)SONDE_IQ_FS_OUT, m17_rx_event, v);
    if (v) { pthread_mutex_lock(&s_m17v_lock); s_m17v = v; pthread_mutex_unlock(&s_m17v_lock); }   /* sonde_stop frees it */
    if (!s_m17 || !siq_start(false)) { sonde_stop(); return false; }
    if (v) m17_rx_set_voice_cb(s_m17, m17_rx_voice, v);
    rtt_printf("m17: NFM channel, link setup, packets%s\n", v ? ", voice" : ", no voice (heap)");
    return true;
}

void sim_dec_m17_voice(float *audio, size_t n)
{
    pthread_mutex_lock(&s_m17v_lock);
    if (s_m17v) (void)m17_voice_read(s_m17v, audio, n);
    pthread_mutex_unlock(&s_m17v_lock);
}

static void on_ism(const char *line, void *u)
{
    (void)u;
    int64_t t = utc_now_ms() % 86400000;
    if (t < 0) t += 86400000;
    char b[80], key[48];
    snprintf(b, sizeof b, "%02d%02d %s", (int)(t / 3600000), (int)(t / 60000 % 60), line);
    if (ism_line_key(line, key, sizeof key)) ui_decode_line_replace(key, b);
    else ui_decode_line(b);
    rtt_printf("ISM %s\n", line);
}

static bool ism_start(void)
{
    sonde_stop();
    mesh_stop();
    s_ism = ism_rx_create((float)SONDE_IQ_FS_OUT, on_ism, NULL);
    if (!s_ism) return false;
    if (s_set.ism_bw == 0) {
        if (!siq_start(false)) { sonde_stop(); return false; }
    } else {
        s_wiq_ring = malloc(WIQ_RING * sizeof *s_wiq_ring);
        if (!s_wiq_ring) { sonde_stop(); return false; }
        ism_rx_set_bandwidth(s_ism, s_set.ism_bw == 1 ? 20000.0f : 40000.0f);
        wide_iq_attach(&s_wiq, s_wiq_ring, WIQ_RING);
        wide_iq_flush(&s_wiq);
        wide_iq_enable(&s_wiq, 1);
        siq_set_shifts();
    }
    return true;
}

static void on_wwv_time(const wwv_time_t *t, void *u)
{
    (void)u;
    double delay = 0, hl, ho;
    if (s_set.qth[0] && geo_locator_to_latlon(s_set.qth, &hl, &ho)) {
        double a = geo_look(hl, ho, 0, 40.68, -105.04, 0).dist_km;
        double b = geo_look(hl, ho, 0, 21.99, -159.76, 0).dist_km;
        delay = (a < b ? a : b) * 1.04 / 299.792;
    }
    const int64_t off = t->offset_ms - (int64_t)llround(delay);
    const int64_t truth = utc_now_ms() - off;
    char line[64];
    if (!s_clock_set || off >= 1000 || off <= -1000) {
        utc_set_ms(utc_now_ms() - off);
        if (s_wwv) wwv_rx_clock_stepped(s_wwv);
        snprintf(line, sizeof line, "clock set from WWV (was %+lld ms off)", (long long)off);
    } else if (off > 20 || off < -20) {
        utc_slew_ms((int32_t)-off);
        snprintf(line, sizeof line, "clock corrected by %+lld ms (WWV)", (long long)-off);
    } else snprintf(line, sizeof line, "clock right to %lld ms (WWV)", (long long)off);
    const bool rtc = rtc_write_ms(truth);
    s_clock_set = true;
    ui_decode_line(line);
    rtt_printf("%s, path delay %.0f ms%s\n", line, delay, rtc ? ", RTC updated" : "");
}

static void on_wwv_text(const char *line, const char *key, void *u)
{
    (void)u;
    if (key) ui_decode_line_replace(key, line); else ui_decode_line(line);
}

static bool wwv_start(void)
{
    sonde_stop();
    s_wwv = malloc(sizeof *s_wwv);
    if (!s_wwv) return false;
    wwv_rx_init(s_wwv, on_wwv_time, on_wwv_text, NULL);
    if (!siq_start(false)) { sonde_stop(); return false; }
    return true;
}

static void wwv_work(void)
{
    if (!s_wwv) return;
    static const char *const ST[3] = { "search", "seconds", "time ok" };
    const char *t = ST[wwv_rx_state(s_wwv)];
    if (strcmp(t, s_st.dec_info)) snprintf(s_st.dec_info, sizeof s_st.dec_info, "%s", t);
}

static bool pocsag_start(void)
{
    sonde_stop();
    s_pocsag = pocsag_rx_create((float)SONDE_IQ_FS_OUT, on_pocsag, NULL);
    if (!s_pocsag || !siq_start(false)) { sonde_stop(); return false; }
    return true;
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

static void start_decoder(int dec)
{
    ui_geo_clear();
    ftx_rx_stop();
    wspr_rx_stop();
    sonde_stop();
    horus_stop();
    sstv_stop();
    wefax_stop();
    aprs_stop();
    mesh_stop();
    free(s_rtty); s_rtty = NULL;
    free(s_ncdxf); s_ncdxf = NULL;
    dec_scratch_clear();                             /* FT8/FT4 and WSPR share it (decoders/dec_scratch.h) */
    ui_spot_store(dec == DEC_FT8 || dec == DEC_FT4 || dec == DEC_WSPR || dec == DEC_NCDXF);
    s_st.decoder_busy = false;
    s_st.dec_info[0] = 0;
    s_spec.guide_x[0] = s_spec.guide_x[1] = -1;
    {
        ftx_rx_opts_t o; ftx_rx_default_opts(&o);
        o.clock_ms = board_millis;
        o.budget_ms = dec == DEC_FT4 ? 900u : 1500u;
        o.deadline_ms = 1850u;                       /* the FreeRTOS port's hard stop (app/main.c) */
        ftx_rx_set_opts(&o);
        ftx_rx_set_mycall(s_set.mycall);
    }
    ui_clear_decodes();
    if (dec == DEC_CW) {
        cw_rx_cfg_t c; cw_rx_default_cfg(&c);
        c.sample_rate = RX_FS_OUT;
        int m = s_set.mode;
        c.pitch_hz = (m == DM_CW || m == DM_USB || m == DM_LSB) ? 0.5f * (s_set.bw_lo[m] + s_set.bw_hi[m]) : 700.0f;
        if (m != DM_CW) c.auto_pitch = true;
        cw_rx_init(&s_cw, &c, on_text, NULL);
    } else if (dec == DEC_WSPR) {
        if (!wspr_rx_start(RX_FS_OUT, 1500.0f)) dec_failed("WSPR");
    } else if (dec == DEC_RTTY) {
        static const float BAUD[] = { 45.45f, 50.0f, 75.0f, 0 }, SHIFT[] = { 85, 170, 425, 450, 850, 0 };
        rtty_auto_cfg_t c; rtty_auto_default_cfg(&c);
        c.sample_rate = RX_FS_OUT;
        c.baud = BAUD[s_set.rtty_baud_i]; c.shift_hz = SHIFT[s_set.rtty_shift_i];
        int m = s_set.mode;
        if (m == DM_USB || m == DM_LSB) {
            float lo = (float)s_set.bw_lo[m], hi = (float)s_set.bw_hi[m];
            c.fmin_hz = lo < 100 ? 100 : lo; c.fmax_hz = hi > 3900 ? 3900 : hi;
        }
        bool usb = m == DM_USB;
        c.reverse = s_set.rtty_rev == 2 ? -1 : (int)(usb ^ (s_set.rtty_rev != 0));
        c.reverse_guess = usb;
        s_rtty = malloc(sizeof *s_rtty);
        if (s_rtty) rtty_auto_init(s_rtty, &c, on_text, NULL);
        else dec_failed("RTTY");
        s_rtty_gen = ~0u;
    } else if (dec == DEC_NAVTEX) {
        navtex_rx_cfg_t c; navtex_rx_default_cfg(&c);
        c.sample_rate = RX_FS_OUT;
        navtex_rx_init(&s_navtex, &c, on_text, NULL);
    } else if (dec == DEC_NCDXF) {
        s_ncdxf = malloc(sizeof *s_ncdxf);
        if (s_ncdxf) ncdxf_rx_init(s_ncdxf, RX_FS_OUT, on_ncdxf, NULL);
        else dec_failed("NCDXF");
    }
    if (dec == DEC_FT8 || dec == DEC_FT4) {
        const ftx_rx_proto_t p = dec == DEC_FT8 ? FTX_RX_FT8 : FTX_RX_FT4;
        if (!ftx_rx_start(p, RX_FS_OUT, 200.0f, 3000.0f)) dec_failed(dec == DEC_FT8 ? "FT8" : "FT4");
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
    static const char *const NAME[DEC_COUNT] = { "off", "CW", "RTTY", "FT8", "FT4", "WSPR", "SONDE", "HORUS", "APRS", "AIS",
        "POCSAG", "SSTV", "MESH", "NAVTEX", "WEFAX", "M17", "ISM", "NCDXF", "WWV" };
    rtt_printf("decoder: %s\n", dec >= 0 && dec < DEC_COUNT ? NAME[dec] : "?");
}

/* ---- the queue from the main loop, and the decoder thread ---- */
#define ARING (1u << 17)                      /* audio: 8.2 s */
#define IQB   64u                             /* I/Q blocks: 0.8 s */
#define BLK   2048u
static float s_aring[ARING];
static uint32_t s_aw, s_ar;
static int64_t s_aw_utc;
static int16_t (*s_iqring)[2 * BLK];
static int64_t s_iq_utc[IQB];
static uint32_t s_iqw, s_iqr;
static atomic_bool s_need_iq;
static settings_t s_cfg; static uint32_t s_cfg_lo; static bool s_cfg_pending, s_cfg_mon;
static bool s_quit, s_busy;
static pthread_mutex_t s_q = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cv = PTHREAD_COND_INITIALIZER;
static pthread_t s_thread;
static bool s_started;

void sim_dec_feed(const float *audio, size_t n, const int16_t *iq, size_t frames, int64_t utc_end_ms)
{
    pthread_mutex_lock(&s_q);
    for (size_t i = 0; i < n; ++i) s_aring[(s_aw + i) % ARING] = audio[i];
    s_aw += (uint32_t)n; s_aw_utc = utc_end_ms;
    if (atomic_load(&s_need_iq) && frames == BLK) {
        if (s_iqw - s_iqr >= IQB) s_iqr = s_iqw - IQB + 1;   /* the decoders fell behind: the oldest goes */
        memcpy(s_iqring[s_iqw % IQB], iq, sizeof s_iqring[0]);
        s_iq_utc[s_iqw % IQB] = utc_end_ms;
        s_iqw++;
    }
    pthread_cond_signal(&s_cv);
    pthread_mutex_unlock(&s_q);
}

bool sim_dec_idle(void)
{
    pthread_mutex_lock(&s_q);
    const bool idle = !s_busy && !s_cfg_pending && s_aw == s_ar && s_iqw == s_iqr;
    pthread_mutex_unlock(&s_q);
    return idle;
}

#define CH(f) (!s_hw_valid || memcmp(&s_set.f, &s_hw.f, sizeof s_set.f) != 0)
static void apply_cfg(void)
{
    if (CH(decoder) || (s_set.decoder == DEC_SONDE && CH(sonde_type)) || (s_set.decoder == DEC_ISM && CH(ism_bw)) ||
        (s_set.decoder == DEC_CW && CH(cw_deep)) || (s_set.decoder == DEC_RTTY && CH(rtty_deep)) ||
        ((s_set.decoder == DEC_CW || s_set.decoder == DEC_RTTY) &&
         (CH(mode) || CH(bw_lo) || CH(bw_hi) || CH(rtty_baud_i) || CH(rtty_shift_i) || CH(rtty_rev))) ||
        (CH(zoom) && (zoom_wide(s_set.zoom) || zoom_wide(s_hw.zoom))) || (s_hw_valid && s_mon != s_hw_mon)) {
        sim_ui_lock(); start_decoder(dec_run()); sim_ui_unlock();
        if (s_hw_valid && CH(decoder)) ts_init();
    } else if (CH(mycall)) ftx_rx_set_mycall(s_set.mycall);
    siq_set_shifts();
    s_hw = s_set; s_hw_valid = true; s_hw_mon = s_mon;
    atomic_store(&s_need_iq, s_siq_ring != NULL || s_wiq_ring != NULL);
}
#undef CH

static void *dec_thread(void *arg)
{
    (void)arg;
    static float buf[1024];
    static int16_t iq[2 * BLK];
    uint32_t last_work = 0;
    for (;;) {
        pthread_mutex_lock(&s_q);
        s_busy = false;
        while (!s_quit && !s_cfg_pending && s_aw == s_ar && s_iqw == s_iqr) {
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 50000000L; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            if (pthread_cond_timedwait(&s_cv, &s_q, &ts) != 0) break;
        }
        if (s_quit) { pthread_mutex_unlock(&s_q); break; }
        s_busy = true;
        const bool cfg = s_cfg_pending;
        if (cfg) { s_set = s_cfg; s_real_lo = s_cfg_lo; s_mon = s_cfg_mon; s_cfg_pending = false; }
        /* the audio, 1024 samples at a time as the firmware's main loop takes it */
        if (s_aw - s_ar > ARING) s_ar = s_aw - ARING;
        uint32_t n = s_aw - s_ar; if (n > 1024) n = 1024;
        for (uint32_t i = 0; i < n; ++i) buf[i] = s_aring[(s_ar + i) % ARING];
        const int64_t t0 = s_aw_utc - (int64_t)(s_aw - s_ar) * 1000 / RX_FS_OUT;
        s_ar += n;
        bool have_iq = s_iqw != s_iqr;
        int64_t iq_utc = 0;
        if (have_iq) { memcpy(iq, s_iqring[s_iqr % IQB], sizeof iq); iq_utc = s_iq_utc[s_iqr % IQB]; s_iqr++; }
        pthread_mutex_unlock(&s_q);

        if (cfg) apply_cfg();
        if (n) {
            const int d = dec_run();
            if (d == DEC_FT8 || d == DEC_FT4) ftx_rx_push(buf, n, t0);
            else if (d == DEC_CW) cw_rx_push(&s_cw, buf, n);
            else if (d == DEC_RTTY) { if (s_rtty) rtty_auto_push(s_rtty, buf, n); }
            else if (d == DEC_NAVTEX) navtex_rx_push(&s_navtex, buf, n);
            else if (d == DEC_NCDXF && s_ncdxf) ncdxf_rx_push(s_ncdxf, buf, n, t0, s_clock_set ? ncdxf_band_now() : -1);
            else if (d == DEC_WEFAX && s_wefax) wefax_rx_push(s_wefax, buf, n);
            else if (d == DEC_WSPR) wspr_rx_push(buf, n, t0);
            else if (d == DEC_HORUS && s_horus) horus_rx_push(s_horus, buf, n);
            else if (d == DEC_SSTV && s_sstv) sstv_rx_push(s_sstv, buf, n);
            else if (d == DEC_APRS && s_aprs) aprs_rx_push(s_aprs, buf, n);
        }
        if (have_iq) {
            sonde_iq_process(&s_siq, iq, BLK);
            s_siq_sh = atomic_load_explicit(&s_siq.head, memory_order_relaxed);
            s_siq_su = iq_utc;
            sonde_iq_process(&s_siq2, iq, BLK);
            wide_iq_process(&s_wiq, iq, BLK);
        }
        if (s_siq_ring) {                              /* the 32 kHz I/Q decoders (app/main.c) */
            static sonde_iq_sample_t sb[512];
            size_t k;
            for (int lim = 0; lim < 16; ++lim) {
                const uint32_t tl = atomic_load_explicit(&s_siq.tail, memory_order_relaxed);
                if ((k = sonde_iq_read(&s_siq, sb, 512)) == 0) break;
                if (s_wwv) wwv_rx_push(s_wwv, (const int16_t *)sb, k, (double)s_siq_su - (double)(int32_t)(s_siq_sh - tl) * 1000.0 / SONDE_IQ_FS_OUT);
                if (s_rs41) rs41_rx_process(s_rs41, (const int16_t *)sb, k);
                if (s_imet) imet_rx_process(s_imet, (const int16_t *)sb, k);
                if (s_c50) c50_rx_process(s_c50, (const int16_t *)sb, k);
                if (s_pocsag) pocsag_rx_process(s_pocsag, (const int16_t *)sb, k);
                if (s_m17) m17_rx_process(s_m17, (const int16_t *)sb, k);
                if (s_ism) ism_rx_process(s_ism, (const int16_t *)sb, k);
                if (s_ais[0]) ais_rx_process(s_ais[0], (const int16_t *)sb, k);
            }
            if (s_m17) LOCKED(s_st.decoder_busy = m17_rx_busy(s_m17) != 0);
            if (s_m17v) while (m17_voice_work(s_m17v) > 0) {}   /* Codec 2: the frames queued (app/main.c m17v_task) */
            if (s_siq2_ring && s_ais[1])
                for (int lim = 0; lim < 16 && (k = sonde_iq_read(&s_siq2, sb, 512)) > 0; ++lim)
                    ais_rx_process(s_ais[1], (const int16_t *)sb, k);
        }
        if ((s_mesh || s_ism) && s_wiq_ring) {
            static int16_t wb[2 * 1024];
            size_t k;
            for (int lim = 0; lim < 24 && (k = wide_iq_read(&s_wiq, wb, 1024)) > 0; ++lim) {
                if (s_mesh) mesh_rx_process(s_mesh, wb, k);
                else ism_rx_process_wide(s_ism, wb, k);
            }
        }
        if (s_ism) LOCKED(s_st.decoder_busy = ism_rx_busy(s_ism));
        if ((dec_run() == DEC_FT8 || dec_run() == DEC_FT4) && ftx_rx_decode_pending()) {
            LOCKED(s_st.decoder_busy = true);
            const uint32_t c0 = board_millis();
            int k = ftx_rx_decode(on_decode, NULL, (float)s_set.min_snr);
            int32_t corr = ts_end_slot();
            LOCKED(s_st.decoder_busy = false; s_st.sync_state = (int)ts_state());
            rtt_printf("-- %d decodes in %lu ms, time sync %s, correction %+ld ms\n", k, (unsigned long)(board_millis() - c0),
                       ts_state() == TS_LOCKED ? "LOCKED" : ts_state() == TS_ACQUIRING ? "acquiring" : "unsynced", (long)corr);
        }
        if (dec_run() == DEC_WSPR && wspr_rx_decode_pending()) {
            LOCKED(s_st.decoder_busy = true);
            const uint32_t c0 = board_millis();
            int k = wspr_rx_decode(on_wspr, NULL, (float)s_set.min_snr);
            LOCKED(s_st.decoder_busy = false);
            rtt_printf("-- WSPR: %d decodes in %lu ms\n", k, (unsigned long)(board_millis() - c0));
        }
        const uint32_t now = board_millis();
        if (now - last_work >= 250u) {                 /* the info strips and the SSTV panel */
            last_work = now;
            sim_ui_lock(); rtty_work(); ncdxf_work(); wwv_work(); sstv_status(); sim_ui_unlock();
        }
        fflush(stdout);
    }
    return NULL;
}

void sim_dec_apply(const settings_t *s, uint32_t lo_hz)
{
    pthread_mutex_lock(&s_q);
    s_cfg = *s; s_cfg_lo = lo_hz; s_cfg_mon = sim_radio_monitor(); s_cfg_pending = true;
    pthread_cond_signal(&s_cv);
    pthread_mutex_unlock(&s_q);
}

void sim_dec_init(ui_status_t *st, spec_t *sp)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_ui, &a);
    s_stp = st; s_specp = sp;
    s_iqring = calloc(IQB, sizeof *s_iqring);
    sonde_iq_init(&s_siq, NULL, 0);
    sonde_iq_init(&s_siq2, NULL, 0);
    wide_iq_init(&s_wiq, NULL, 0);
    ts_init();
    s_started = pthread_create(&s_thread, NULL, dec_thread, NULL) == 0;
}

void sim_dec_stop(void)
{
    if (!s_started) return;
    pthread_mutex_lock(&s_q); s_quit = true; pthread_cond_signal(&s_cv); pthread_mutex_unlock(&s_q);
    pthread_join(s_thread, NULL);
    s_started = false;
}
