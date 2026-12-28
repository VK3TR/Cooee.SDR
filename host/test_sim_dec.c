/* test_sim_dec.c: the desktop simulator's decoders (sim/sim_dec.c) on its synthetic band.
 * The firmware's own decoders, fed by the simulator's receiver, must read back what the
 * band sends: every FT8 message of two slots, WSPR messages, the RTTY and CW calls.
 * Simulated time runs as fast as the computer allows; the UI is stubbed to collect the text. */
#include "sim_dec.h"
#include "sim_rx.h"
#include "sim_band.h"
#include "sim_radio.h"
#include "utc_clock.h"
#include "ili9488.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>

/* the panel and the UI: not drawn, the decoders' text collected */
void lcd_bus_reset_pin(bool h) { (void)h; }
void lcd_bus_delay_ms(uint32_t ms) { (void)ms; }
void lcd_bus_cmd(uint8_t c, const uint8_t *d, size_t n) { (void)c; (void)d; (void)n; }
void lcd_bus_pixels_begin(void) {}
void lcd_bus_pixels(const uint8_t *rgb, size_t n) { (void)rgb; (void)n; }
void lcd_bus_pixels_end(void) {}
static char s_text[65536]; static size_t s_tn;
/* the text, runs of spaces as one (WSPR prints power 7 as " 7") */
static void add(const char *t)
{
    for (; *t && s_tn + 2 < sizeof s_text; ++t)
        if (!(*t == ' ' && s_tn && s_text[s_tn - 1] == ' ')) s_text[s_tn++] = *t;
    s_text[s_tn] = 0;
}
void ui_decode_line(const char *l) { add(l); add("\n"); }
void ui_decode_line_replace(const char *k, const char *l) { (void)k; ui_decode_line(l); }
void ui_decode_text(const char *t) { add(t); }
void ui_clear_decodes(void) {}
void ui_spot_store(bool on) { (void)on; }
void ui_wspr_spot(const char *t, float s, int64_t ms) { (void)t; (void)s; (void)ms; }
void ui_ft8_spot(const char *t, float s, int64_t ms) { (void)t; (void)s; (void)ms; }
void ui_sstv_attach(const uint16_t *img) { (void)img; }
void ui_sstv_rows(int a, int b) { (void)a; (void)b; }
void ui_sstv_text(int l, const char *t) { (void)l; (void)t; }
void ui_geo_set(double a, double b) { (void)a; (void)b; }
void ui_geo_clear(void) {}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL: " __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static settings_t S; static ui_status_t ST; static spec_t SP;
static double s_t;                                           /* seconds since midnight UTC */
static const int64_t DAY0 = 1798416000000LL;                 /* 2026-12-28 00:00 UTC, in ms */
static uint32_t s_tick;

static void apply(void) { sim_rx_apply(&S, NULL); sim_view(&S, sim_rx_lo(&S), &ST, &SP); sim_dec_apply(&S, sim_rx_lo(&S)); }
static void wait_idle(void) { while (!sim_dec_idle()) sched_yield(); }
/* run the receiver and the decoders to time `until` */
static void run_to(double until)
{
    static float l[SIM_RX_AUDIO_MAX], r[SIM_RX_AUDIO_MAX];
    while (s_t < until) {
        sim_rx_block(&S, s_t, l, r);
        s_t += SIM_RX_FRAMES / 160000.0;
        for (s_tick += SIM_RX_FRAMES; s_tick >= 160u; s_tick -= 160u) utc_tick_1khz();
        size_t n; const float *a = sim_rx_dec_audio(&n);
        sim_dec_feed(a, n, sim_rx_iq(), SIM_RX_FRAMES, utc_now_ms());
        wait_idle();
    }
}
static void start(int dec, uint32_t hz, int mode, double t)
{
    S.decoder = (uint8_t)dec; S.freq_hz = hz; S.mode = (uint8_t)mode;
    s_t = t; utc_init(DAY0 + (int64_t)llround(t * 1000.0)); s_tick = 0;
    s_tn = 0; s_text[0] = 0;
    apply(); wait_idle();
}

int main(void)
{
    if (!freopen("/dev/null", "w", stdout)) return 2;         /* the decoders' console lines; results go to stderr */
    settings_defaults(&S);
    S.rf_gain = 30; S.agc_mode = AGC_MEDIUM; S.zoom = 1; S.min_snr = -30;
    spec_init(&SP);
    sim_rx_init();
    sim_dec_init(&ST, &SP);

    /* FT8 on 20 m: two slots; every message the band sends is read back, nothing else appears */
    {
        start(DEC_FT8, 14074000, DM_USB, 36000.0 - 1.0);    /* 09:59:59 */
        run_to(36000.0 + 30.0 + 0.5);
        int want = 0, got = 0;
        for (int slot = 0; slot < 2; ++slot) {
            sim_dig_t d[16];
            const int n = sim_band_digital(14074000, SIM_SIG_FT8, 36000.0 + 15.0 * slot + 1.0, d, 16);
            for (int i = 0; i < n; ++i) {
                char line[64]; snprintf(line, sizeof line, "1000%02d", 15 * slot);
                want++;
                for (const char *p = strstr(s_text, line); p; p = strstr(p + 1, line))
                    if (!strncmp(strchr(p, '~') + 2, d[i].text, strlen(d[i].text))) { got++; break; }
            }
        }
        int lines = 0; for (const char *p = s_text; *p; ++p) lines += *p == '\n';
        CHECK(want >= 8 && got >= want - 1 && lines == got, "FT8: %d of %d messages read back, %d lines\n%s", got, want, lines, s_text);
        fprintf(stderr, "ok: FT8 %d of %d messages\n", got, want);
    }

    /* WSPR on 30 m: one 2-minute slot; the stronger signals (above -26 dB SNR in 2.5 kHz) are read back */
    {
        start(DEC_WSPR, 10138700, DM_USB, 36000.0 - 0.5);
        run_to(36000.0 + 120.0 + 1.0);
        sim_dig_t d[16];
        const int n = sim_band_digital(10138700, SIM_SIG_WSPR, 36000.0 + 10.0, d, 16);
        const double noise = sim_band_noise_dbm_hz(10.14e6) + 10.0 * log10(2500.0);
        int strong = 0, got = 0, wrong = 0;
        for (int i = 0; i < n; ++i) {
            const bool found = strstr(s_text, d[i].text) != NULL;
            if (d[i].dbm - noise > -26.0) { strong++; got += found; }
        }
        for (const char *p = s_text; *p; p = strchr(p, '\n') + 1) {      /* each line's message is one the band sent */
            bool ok = false;
            for (int i = 0; i < n && !ok; ++i) { const char *q = strstr(p, d[i].text); ok = q && q < strchr(p, '\n'); }
            wrong += !ok;
            if (!strchr(p, '\n')) break;
        }
        CHECK(strong >= 2 && got >= strong - 1 && wrong == 0, "WSPR: %d of %d strong signals read back, %d wrong\n%s", got, strong, wrong, s_text);
        fprintf(stderr, "ok: WSPR %d of %d strong signals (%d sent)\n", got, strong, n);
    }

    /* RTTY on 20 m (LSB, the preset's tones): the station's call comes through */
    {
        start(DEC_RTTY, 14085000, DM_LSB, 40000.0);
        run_to(40000.0 + 25.0);
        const char *msg = sim_band_rtty_text(14085000 - 2210.0);
        char call[32] = ""; sscanf(strstr(msg, "DE ") ? strstr(msg, "DE ") + 3 : "", "%31s", call);
        char want[64]; snprintf(want, sizeof want, "DE %s %s", call, call);
        CHECK(call[0] && strstr(s_text, want), "RTTY: \"%s\" not copied: %s", want, s_text);
        fprintf(stderr, "ok: RTTY copies \"%s\"\n", want);
    }

    /* CW on 40 m (the calling frequency): "CQ CQ DE SIM" */
    {
        start(DEC_CW, 7030000, DM_CW, 41000.0);
        run_to(41000.0 + 25.0);
        CHECK(strstr(s_text, "CQ CQ DE SIM") != NULL, "CW: not copied: %s", s_text);
        fprintf(stderr, "ok: CW copies the call\n");
    }

    sim_dec_stop();
    if (!fails) fprintf(stderr, "sim_dec: all passed\n");
    fflush(stdout);
    return fails ? 1 : 0;
}
