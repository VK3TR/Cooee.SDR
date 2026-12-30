/* test_sim_mon.c: the simulator's DECODE > MONITOR and SCAN (sim/sim_mon.c), on the synthetic band,
 * through the firmware's own UI and monitor (ui/ui.c, ui/sigmon.c) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "sigmon.h"
#include "spec_fft.h"
#include "ili9488.h"
#include "sim_mon.h"
#include "sim_radio.h"
#include "sim_rx.h"
#include "sim_band.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } \
                           else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* the panel: nothing to see here */
void lcd_bus_reset_pin(bool h) { (void)h; }
void lcd_bus_delay_ms(uint32_t ms) { (void)ms; }
void lcd_bus_cmd(uint8_t c, const uint8_t *d, size_t n) { (void)c; (void)d; (void)n; }
void lcd_bus_pixels_begin(void) {}
void lcd_bus_pixels(const uint8_t *rgb, size_t n) { (void)rgb; (void)n; }
void lcd_bus_pixels_end(void) {}

static settings_t S;
static ui_status_t ST;
static spec_t SP;
static uint32_t s_now = 1000;

/* the main loop's monitor part for ms milliseconds, in 10 ms passes */
static void run(uint32_t ms)
{
    for (uint32_t end = s_now + ms; s_now < end; s_now += 10) {
        ST.now_ms = s_now;
        sim_mon_sync();
        sim_mon_scan_work(&S, s_now, 43200.0 + s_now / 1000.0);
    }
}

int main(void)
{
    settings_defaults(&S);
    S.freq_hz = 7100000; S.mode = DM_LSB; S.decoder = DEC_FT8; S.zoom = 1; S.rf_gain = 30; S.lna_gr = 0;
    spec_init(&SP);
    ili9488_init();
    sim_rx_init();
    sim_mon_init(&ST);
    ST.now_ms = s_now;
    ui_init(&S, &ST, &SP);
    sim_rx_apply(&S, NULL);

    /* the plan, as app/main.c: 7000-7300 kHz in 120 kHz steps, half a step in on the first sweep */
    CHECK(sim_mon_step_hz(7000000, 0, 0) == 7060000 && sim_mon_steps(7000000, 7300000, 0) == 3 &&
          sim_mon_step_hz(7000000, 1, 0) == 7000000 && sim_mon_steps(7000000, 7300000, 1) == 3,
          "the steps: %lu kHz first, %d steps; the other plan %lu kHz, %d", (unsigned long)sim_mon_step_hz(7000000, 0, 0) / 1000,
          sim_mon_steps(7000000, 7300000, 0), (unsigned long)sim_mon_step_hz(7000000, 1, 0) / 1000, sim_mon_steps(7000000, 7300000, 1));

    /* the monitor on: it gets its rows, and the decoder and the audio scope go (FT8 was on) */
    CHECK(sim_dec_run(&S) == DEC_FT8 && sim_audio_scope(&S), "before: FT8 runs on its audio scope");
    ui_mon_cmd(UI_MON_ON);
    run(10);
    CHECK(sim_mon_rows() && ui_mon() && ui_mon()->cap == SIGMON_CAP, "the monitor on: %d rows given", ui_mon() ? ui_mon()->cap : -1);
    CHECK(sim_dec_run(&S) == DEC_OFF && !sim_audio_scope(&S), "the monitor on: no decoder, the spectrum shows the RF");

    /* a scan of 7.0-7.3 MHz: 3 steps of 20 ms a sweep, no audio meanwhile */
    ui_scan_cmd(UI_SCAN_RUN, 7000000, 7300000);
    run(3000);
    CHECK(sim_mon_scanning(), "scanning");
    CHECK(ST.scan_sweep_ms >= 50 && ST.scan_sweep_ms <= 70, "a sweep of 3 steps takes %lu ms (expect 60)", (unsigned long)ST.scan_sweep_ms);

    /* a scan of 600 kHz around the band's first carrier above -95 dBm (40 m has none): each strong
     * carrier in it (not a stronger signal's sideband) is listed within 200 Hz */
    sim_sig_t sig[256];
    int ns = sim_band_find(5000000.0, 20000000.0, sig, 256);
    double c0 = 0;
    for (int i = 0; i < ns && !c0; ++i) if (sig[i].kind == SIM_SIG_CARRIER && sig[i].dbm >= -95.0f) c0 = sig[i].hz;
    CHECK(c0 > 0, "a carrier above -95 dBm on 5-20 MHz: %.1f kHz", c0 / 1e3);
    const uint32_t a = (uint32_t)(c0 - 300000.0) / 1000u * 1000u, b = a + 600000u;
    ui_mon_cmd(UI_MON_CLEAR);
    ui_scan_cmd(UI_SCAN_RUN, a, b);
    run(4000);
    ns = sim_band_find((double)a, (double)b, sig, 256);
    int strong = 0, found = 0;
    for (int i = 0; i < ns; ++i) {
        if (sig[i].dbm < -105.0f || sig[i].kind != SIM_SIG_CARRIER) continue;
        bool beside = false;                                     /* within 4.5 kHz of one 6 dB stronger: its sideband (sigmon) */
        for (int j = 0; j < ns; ++j) beside |= j != i && fabs(sig[j].hz - sig[i].hz) <= 4500.0 && sig[j].dbm >= sig[i].dbm + 6.0f;
        if (beside) continue;
        strong++;
        for (int k = 0; k < ui_mon()->cap; ++k) {
            const sigmon_ent_t *e = &ui_mon()->e[k];
            if ((e->flags & SIGMON_USED) && fabs((double)e->hz - sig[i].hz) <= 200.0) { found++; break; }
        }
    }
    int live = 0;
    const int rows = sigmon_count(ui_mon(), s_now, &live);
    CHECK(strong > 0 && found == strong, "the band's carriers above -105 dBm on %lu-%lu kHz: %d of %d listed within 200 Hz (%d rows)",
          (unsigned long)a / 1000, (unsigned long)b / 1000, found, strong, rows);
    CHECK(rows > 0 && live > 0, "rows %d, live %d", rows, live);

    /* LISTEN for 2 s, then RESUME: the pause is not a sweep's time (app/scan_time.h) */
    const uint32_t sweep = ST.scan_sweep_ms;
    ui_scan_cmd(UI_SCAN_LISTEN, a, b);
    run(2000);
    CHECK(!sim_mon_scanning(), "LISTEN: not sweeping (audio and spectrum back)");
    ui_scan_cmd(UI_SCAN_RUN, a, b);
    run(1000);
    CHECK(sweep >= 90 && ST.scan_sweep_ms <= sweep + 20, "after a 2 s LISTEN the sweep reads %lu ms (%lu before)",
          (unsigned long)ST.scan_sweep_ms, (unsigned long)sweep);

    /* the monitor off: the rows go back, the decoder and its scope return */
    ui_mon_cmd(UI_MON_OFF);
    run(10);
    CHECK(!sim_mon_rows() && !sim_mon_scanning() && sim_dec_run(&S) == DEC_FT8 && sim_audio_scope(&S), "the monitor off: FT8 again, no scan");

    if (fails) { printf("sim_mon: %d FAILED\n", fails); return 1; }
    printf("sim_mon: all passed\n");
    return 0;
}
