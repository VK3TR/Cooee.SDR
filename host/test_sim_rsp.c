/* test_sim_rsp.c: the simulator's SDRplay RSP2 source (sim/sim_rsp.c), with a stand-in for the
 * SDRplay API: it takes a retune one block later and says so with the API's rf_changed flag,
 * as the real API does, and its antenna hears one carrier at 7.100 MHz.
 * Part 1: the core (buffer, retunes, hops, gains). Part 2: the receiver, the panorama, the wide
 * view and a monitor scan on it (sim_rx.c, sim_mon.c, the firmware's UI and monitor). */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim_rsp.h"
#include "sim_rx.h"
#include "sim_radio.h"
#include "sim_mon.h"
#include "ui.h"
#include "sigmon.h"
#include "spec_fft.h"
#include "ili9488.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } \
                           else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

void lcd_bus_reset_pin(bool h) { (void)h; }
void lcd_bus_delay_ms(uint32_t ms) { (void)ms; }
void lcd_bus_cmd(uint8_t c, const uint8_t *d, size_t n) { (void)c; (void)d; (void)n; }
void lcd_bus_pixels_begin(void) {}
void lcd_bus_pixels(const uint8_t *rgb, size_t n) { (void)rgb; (void)n; }
void lcd_bus_pixels_end(void) {}

/* ---- the stand-in device ---- */
#define CARRIER_HZ 7100000.0
static struct {
    uint32_t lo, next; bool pending; int retunes;
    int grdb, lna, gains;
    double ph; int16_t amp;
    uint32_t count;                      /* part 1: samples numbered, xi = n, xq = -n */
    bool tone;
} D;
static bool f_set_freq(void *ctx, uint32_t hz) { (void)ctx; D.next = hz; D.pending = true; D.retunes++; return true; }
static bool f_set_gain(void *ctx, int g, int l) { (void)ctx; D.grdb = g; D.lna = l; D.gains++; return true; }
static const sim_rsp_ops_t OPS = { f_set_freq, f_set_gain, NULL };

/* the API's stream thread: n frames at the frequency in effect */
static void pump(sim_rsp_t *r, size_t n)
{
    static int16_t xi[8192], xq[8192];
    const bool changed = D.pending;
    if (D.pending) { D.lo = D.next; D.pending = false; }
    const double w = 2.0 * M_PI * (CARRIER_HZ - D.lo) / SIM_RSP_FS;
    const bool hear = fabs(CARRIER_HZ - D.lo) < 70000.0;    /* inside the 200 kHz IF filter */
    for (size_t i = 0; i < n; ++i) {
        if (D.tone) {
            const double nz = ((double)rand() / RAND_MAX - 0.5) * 600.0;   /* a noise floor near -130 dBm */
            xi[i] = (int16_t)lrint((hear ? D.amp * cos(D.ph) : 0) + nz);
            xq[i] = (int16_t)lrint((hear ? D.amp * sin(D.ph) : 0) + ((double)rand() / RAND_MAX - 0.5) * 600.0);
            D.ph += w;
        } else { xi[i] = (int16_t)(D.count & 0x7fff); xq[i] = (int16_t)-(int16_t)(D.count & 0x7fff); D.count++; }
    }
    D.ph = fmod(D.ph, 2.0 * M_PI);
    sim_rsp_feed(r, xi, xq, n, changed);
}

/* ---- part 1: the core ---- */
static void part1(void)
{
    CHECK(sim_rsp_grdb(30) == 29 && sim_rsp_grdb(0) == 59 && sim_rsp_grdb(50) == 20 && sim_rsp_grdb(-5) == 59,
          "IF gain 30/0/50 dB: gain reduction %d/%d/%d dB (the API's 20-59)", sim_rsp_grdb(30), sim_rsp_grdb(0), sim_rsp_grdb(50));
    CHECK(sim_rsp_lna_state(7000000, false, 0) == 0 && sim_rsp_lna_state(7000000, false, 24) == 4 &&
          sim_rsp_lna_state(7000000, true, 24) == 3 && sim_rsp_lna_state(500000000, false, 7) == 1 &&
          sim_rsp_lna_state(1500000000, false, 4.5f) == 1 && sim_rsp_lna_state(7000000, false, 43) == 7,
          "LNA states: 7 MHz 0/24 dB -> 0/4, Hi-Z 24 dB -> 3 (18 dB), 500 MHz 7 dB -> 1, 1.5 GHz 4.5 dB -> 1, 43 dB -> 7 (45)");
    sim_rsp_ant_t a;
    CHECK(sim_rsp_parse_ant("hiz", &a) && a == SIM_RSP_ANT_HIZ && sim_rsp_parse_ant("B", &a) && a == SIM_RSP_ANT_B && !sim_rsp_parse_ant("c", &a),
          "--rsp-ant A, B, HIZ");

    memset(&D, 0, sizeof D); D.lo = 7088000;
    sim_rsp_t *r = sim_rsp_core(&OPS, NULL, SIM_RSP_ANT_A, 7088000);
    static int16_t lr[2 * 4096];
    /* the first 30 ms fill before the receiver reads: zeros meanwhile */
    pump(r, 2048);
    size_t got = sim_rsp_read(r, 1.0f, lr, 2048);
    CHECK(got == 0 && lr[0] == 0 && lr[4095] == 0, "filling: zeros, %zu frames from the stream", got);
    pump(r, 2048); pump(r, 2048);
    got = sim_rsp_read(r, 1.0f, lr, 2048);
    CHECK(got == 2048 && lr[0] == 0 && lr[1] == 0 && lr[2] == -1 && lr[3] == 1 && lr[2 * 2047 + 1] == 2047,
          "30 ms in: 2048 frames in order, L = Q, R = I (frame 1: L %d, R %d)", lr[2], lr[3]);
    /* gain scales on the way out */
    got = sim_rsp_read(r, 2.0f, lr, 1024);
    CHECK(got == 1024 && lr[1] == 2 * 2048, "gain x2: frame 2048 reads %d", lr[1]);

    /* a retune: the device is asked at once; frames before its rf_changed are the old frequency and
     * are dropped, then SIM_RSP_SETTLE more; the receiver gets zeros until 30 ms of the new one */
    sim_rsp_tune(r, 14188000);
    CHECK(D.retunes == 1 && D.next == 14188000, "retune: the device asked for %lu Hz", (unsigned long)D.next);
    sim_rsp_tune(r, 14188000);
    CHECK(D.retunes == 1, "the same LO again: not asked twice");
    const uint32_t first = D.count;
    pump(r, 2048);                                          /* carries rf_changed */
    pump(r, 4096);
    got = sim_rsp_read(r, 1.0f, lr, 2048);
    CHECK(got == 2048 && lr[1] == (int16_t)((first + SIM_RSP_SETTLE) & 0x7fff) && sim_rsp_tuned(r) == 14188000,
          "after the retune: frame %d first (%u + %u settling)", lr[1], first, SIM_RSP_SETTLE);

    /* a hop (scan step): retunes; false until the block has come; the receiver reads zeros meanwhile and
     * the tuner does not go home while hops keep coming */
    static int16_t seg[2 * SPEC_FFT_N];
    CHECK(!sim_rsp_hop(r, 7300000, 1.0f, seg, SPEC_FFT_N) && D.next == 7300000, "hop: retune to 7.3 MHz asked, no block yet");
    const uint32_t hfirst = D.count;
    pump(r, 1024);
    CHECK(!sim_rsp_hop(r, 7300000, 1.0f, seg, SPEC_FFT_N), "hop: %d of %d frames: not yet", 1024 - SIM_RSP_SETTLE, SPEC_FFT_N);
    pump(r, 2048);
    CHECK(sim_rsp_hop(r, 7300000, 1.0f, seg, SPEC_FFT_N) && seg[1] == (int16_t)((hfirst + SIM_RSP_SETTLE) & 0x7fff) &&
          seg[2 * (SPEC_FFT_N - 1) + 1] == (int16_t)((hfirst + SIM_RSP_SETTLE + SPEC_FFT_N - 1) & 0x7fff),
          "hop: the block, frames %d.. after the retune", seg[1]);
    got = sim_rsp_read(r, 1.0f, lr, 2048);
    CHECK(got == 0, "while hopped: the receiver reads zeros");
    /* no more hops: after SIM_RSP_HOME_AFTER reads the tuner goes back to the receiver's LO */
    const int rt = D.retunes;
    for (unsigned k = 0; k < SIM_RSP_HOME_AFTER + 1; ++k) { sim_rsp_read(r, 1.0f, lr, 2048); pump(r, 2048); }
    CHECK(D.retunes == rt + 1 && D.next == 14188000, "no hop for %u reads: back to %lu Hz", SIM_RSP_HOME_AFTER, (unsigned long)D.next);
    /* a hop abandoned (the scan stopped mid-step) does not keep the tuner away */
    CHECK(!sim_rsp_hop(r, 7420000, 1.0f, seg, SPEC_FFT_N), "a hop started, never collected");
    for (unsigned k = 0; k < SIM_RSP_HOME_AFTER + 1; ++k) { sim_rsp_read(r, 1.0f, lr, 2048); pump(r, 2048); }
    CHECK(D.next == 14188000, "abandoned: back home");
    pump(r, 8192);
    got = sim_rsp_read(r, 1.0f, lr, 2048);
    CHECK(got == 2048, "home again: the receiver reads the stream");

    /* the API never says rf_changed: after 0.2 s the retune is taken as done */
    sim_rsp_tune(r, 3600000);
    D.pending = false;                                      /* the stand-in loses the flag */
    for (uint32_t n = 0; n < SIM_RSP_RETUNE_TIMEOUT + 8192; n += 2048) pump(r, 2048);
    got = sim_rsp_read(r, 1.0f, lr, 2048);
    CHECK(sim_rsp_tuned(r) == 3600000 && got == 2048, "no rf_changed: tuned after the 0.2 s timeout");

    /* lag: nobody reads for 0.3 s: the oldest go, back to 30 ms; a gap: zeros, then 30 ms refill */
    uint32_t un, dr, ov;
    sim_rsp_counts(r, &un, &dr, &ov);
    const uint32_t dr0 = dr, un0 = un;
    for (int k = 0; k < 24; ++k) pump(r, 2048);
    got = sim_rsp_read(r, 1.0f, lr, 2048);
    sim_rsp_counts(r, &un, &dr, &ov);
    CHECK(got == 2048 && dr > dr0, "0.3 s unread: %lu frames dropped to keep the lag at 30 ms", (unsigned long)(dr - dr0));
    got = sim_rsp_read(r, 1.0f, lr, 4096);
    sim_rsp_counts(r, &un, &dr, &ov);
    CHECK(got == SIM_RSP_PRIME - 2048 && un == un0 + 1 && lr[2 * 4095 + 1] == 0, "the buffer runs dry: %zu frames, the rest zeros, one gap", got);

    /* the receiver's clock: it waits for 30 ms after a gap, then for each block */
    CHECK(sim_rsp_waiting(r, 2048), "dry: the receiver waits");
    pump(r, 2048);
    CHECK(sim_rsp_waiting(r, 2048), "2048 frames after a gap: still waits for 30 ms");
    pump(r, 4096);
    CHECK(!sim_rsp_waiting(r, 2048), "30 ms: a block to read");
    sim_rsp_read(r, 1.0f, lr, 4096);
    CHECK(sim_rsp_waiting(r, 4096) && !sim_rsp_waiting(r, 1024), "after a 4096-frame read: a 1024-frame block to read, not a 4096");
    CHECK(!sim_rsp_hop(r, 7100000, 1.0f, seg, SPEC_FFT_N) && !sim_rsp_waiting(r, 2048), "hopped away: the receiver keeps its own pace");
    for (unsigned k = 0; k < SIM_RSP_HOME_AFTER + 1; ++k) { sim_rsp_read(r, 1.0f, lr, 2048); pump(r, 2048); }

    /* gains: sent once, again only when they change */
    D.gains = 0;
    sim_rsp_gain(r, 30, 24.0f, 7100000); sim_rsp_gain(r, 30, 24.0f, 7100000);
    CHECK(D.gains == 1 && D.grdb == 29 && D.lna == 4, "gains: IF 30 dB, 24 dB reduction -> gRdB %d, LNA state %d, sent %d time(s)", D.grdb, D.lna, D.gains);
    sim_rsp_gain(r, 27, 24.0f, 7100000);
    CHECK(D.gains == 2 && D.grdb == 32, "the back-off takes 3 dB: gRdB %d", D.grdb);

    /* events */
    sim_rsp_event_overload(r, true);
    char st[96]; sim_rsp_state(r, st, sizeof st);
    sim_rsp_counts(r, &un, &dr, &ov);
    CHECK(!strcmp(st, "overload") && ov == 1, "overload: \"%s\", %lu", st, (unsigned long)ov);
    sim_rsp_event_overload(r, false);
    sim_rsp_event_removed(r);
    sim_rsp_state(r, st, sizeof st);
    CHECK(!sim_rsp_ok(r) && strstr(st, "unplugged") && sim_rsp_hop(r, 7500000, 1.0f, seg, SPEC_FFT_N) == false &&
          sim_rsp_hop(r, 7500000, 1.0f, seg, SPEC_FFT_N) && seg[0] == 0, "unplugged: \"%s\"; a hop gives zeros, not a hang", st);
    sim_rsp_close(r);
}

/* the stream thread and the receiver at once: frames come out in order, none twice */
static sim_rsp_t *s_tr; static volatile int s_stop;
static void *producer(void *arg)
{
    (void)arg;
    static int16_t xi[512], xq[512]; uint32_t n = 0;
    while (!s_stop) {
        for (int i = 0; i < 512; ++i, ++n) { xi[i] = (int16_t)(n & 0x7fff); xq[i] = 0; }
        sim_rsp_feed(s_tr, xi, xq, 512, false);
        struct timespec ts = { 0, 200000 }; nanosleep(&ts, NULL);
    }
    return NULL;
}
static void part1_threads(void)
{
    s_tr = sim_rsp_core(&OPS, NULL, SIM_RSP_ANT_A, 7088000);
    pthread_t t; pthread_create(&t, NULL, producer, NULL);
    static int16_t lr[2 * 2048];
    int bad = 0; long frames = 0; int16_t last = -1;
    for (int k = 0; k < 400; ++k) {
        const size_t got = sim_rsp_read(s_tr, 1.0f, lr, 2048);
        for (size_t i = 0; i < got; ++i) {
            const int16_t v = lr[2 * i + 1];
            if (last >= 0 && v != (int16_t)((last + 1) & 0x7fff) && i) bad++;
            last = v;
        }
        frames += (long)got;
        struct timespec ts = { 0, 2000000 }; nanosleep(&ts, NULL);
    }
    s_stop = 1; pthread_join(t, NULL);
    CHECK(frames > 100000 && bad == 0, "two threads: %ld frames read, %d out of order within a block", frames, bad);
    sim_rsp_close(s_tr);
}

/* ---- part 2: the receiver on the stand-in ---- */
static settings_t S; static ui_status_t ST; static spec_t SP;
static sim_rsp_t *s_r;
static uint32_t s_now = 1000;
static float L[SIM_RX_AUDIO_MAX], R[SIM_RX_AUDIO_MAX];

/* one receiver block (12.8 ms) and the 12.8 ms the device sends meanwhile; the scan's steps */
static void block(void)
{
    pump(s_r, SIM_RX_FRAMES);
    sim_rx_block(&S, 43200.0 + s_now / 1000.0, L, R);
    s_now += 13;
    ST.now_ms = s_now;
    sim_mon_sync();
    sim_rx_mute(sim_mon_scanning());
    sim_mon_scan_work(&S, s_now, 43200.0 + s_now / 1000.0);
}
static void run(uint32_t ms) { for (uint32_t end = s_now + ms; s_now < end;) block(); }

static void part2(void)
{
    memset(&D, 0, sizeof D); D.tone = true; D.amp = 2000;
    settings_defaults(&S);
    S.freq_hz = 7100000; S.mode = DM_AM; S.decoder = DEC_OFF; S.zoom = 1; S.rf_gain = 30; S.lna_gr = 0; S.att_db = 0;
    D.lo = 7074000;
    s_r = sim_rsp_core(&OPS, NULL, SIM_RSP_ANT_A, 7074000);
    spec_init(&SP); ili9488_init(); sim_rx_init(); sim_mon_init(&ST);
    sim_rx_use_rsp(s_r, 1.0f);
    ST.now_ms = s_now;
    ui_init(&S, &ST, &SP);
    sim_rx_apply(&S, NULL);
    CHECK(D.next == sim_default_lo(&S) && D.next == 7088000 && D.grdb == 29 && D.lna == 0,
          "the radio's LO for a 7.100 MHz dial: the RSP2 asked for %lu Hz, gRdB %d, LNA %d", (unsigned long)D.next, D.grdb, D.lna);
    run(500);
    CHECK(D.lo == 7088000 && sim_rx_lo(&S) == 7088000, "tuned: %lu Hz", (unsigned long)D.lo);
    /* the carrier in the panorama at the dial's column (I and Q the right way round) */
    sim_view(&S, sim_rx_lo(&S), &ST, &SP);
    float cols[SPEC_COLS]; int8_t pos[SPEC_COLS];
    sim_rx_columns(&S, &SP, &ST, 43200.0, cols, pos);
    int pk = 0; for (int c = 1; c < SPEC_COLS; ++c) if (cols[c] > cols[pk]) pk = c;
    const double pk_hz = ST.centre_hz + (pk - SPEC_COLS / 2 + 0.5) * (double)ST.hz_per_col;
    CHECK(fabs(pk_hz - CARRIER_HZ) <= ST.hz_per_col, "panorama: the peak at %.0f Hz (carrier %.0f), column %d", pk_hz, CARRIER_HZ, pk);
    /* the S-meter reads it; the AM audio is there (a carrier: a steady level, not zeros) */
    sim_rx_status(&S, &ST);
    run(300); sim_rx_status(&S, &ST);
    CHECK(ST.smeter_dbm > -100.0f, "S-meter: %.1f dBm", (double)ST.smeter_dbm);
    /* the RF gain knob reaches the RSP2 */
    settings_t p = S; S.rf_gain = 20; sim_rx_apply(&S, &p); run(50);
    CHECK(D.grdb == 39, "RF gain 20 dB: gRdB %d", D.grdb);
    p = S; S.lna_gr = 1; sim_rx_apply(&S, &p); run(50);
    CHECK(D.lna == 4, "LNA reduction on (24 dB at 7 MHz): LNA state %d", D.lna);
    p = S; S.rf_gain = 30; S.lna_gr = 0; sim_rx_apply(&S, &p); run(50);

    /* the wide view (480 kHz, 4 segments): the RSP2 hops; within 0.8 s every segment is drawn and the
     * carrier is at its frequency */
    p = S; S.zoom = ZOOM_WIDE; sim_rx_apply(&S, &p);
    sim_view(&S, sim_rx_lo(&S), &ST, &SP);
    const int rt0 = D.retunes;
    for (int f = 0; f < 8; ++f) { run(100); sim_rx_columns(&S, &SP, &ST, 43200.0, cols, NULL); }
    int blank = 0; pk = 0;
    for (int c = 0; c < SPEC_COLS; ++c) { blank += cols[c] <= SPEC_NO_DATA_DB; if (cols[c] > cols[pk]) pk = c; }
    const double wpk = ST.centre_hz + (pk - SPEC_COLS / 2 + 0.5) * (double)ST.hz_per_col;
    CHECK(blank == 0 && fabs(wpk - CARRIER_HZ) <= ST.hz_per_col && D.retunes - rt0 >= 4,
          "wide view: %d blank columns, the peak at %.0f Hz, %d retunes", blank, wpk, D.retunes - rt0);
    p = S; S.zoom = 1; sim_rx_apply(&S, &p);
    run(600);
    CHECK(D.lo == 7088000, "out of the wide view: back at %lu Hz", (unsigned long)D.lo);

    /* a monitor scan of 6.9-7.4 MHz: every step a real hop; the carrier listed within 200 Hz; the sweep
     * time is what the hops take */
    ui_mon_cmd(UI_MON_ON); run(20);
    ui_scan_cmd(UI_SCAN_RUN, 6900000, 7400000);
    run(4000);
    CHECK(sim_mon_scanning() && ST.scan_sweep_ms > 0, "scanning, a sweep of %lu ms", (unsigned long)ST.scan_sweep_ms);
    int found = 0;
    for (int k = 0; k < ui_mon()->cap; ++k) {
        const sigmon_ent_t *e = &ui_mon()->e[k];
        if ((e->flags & SIGMON_USED) && fabs((double)e->hz - CARRIER_HZ) <= 200.0) found++;
    }
    int live = 0; const int rows = sigmon_count(ui_mon(), s_now, &live);
    CHECK(found == 1, "the scan lists the 7.100 MHz carrier (%d rows)", rows);
    sim_rx_status(&S, &ST);
    CHECK(ST.smeter_dbm > -150.0f, "while the RSP2 hops the S-meter holds: %.1f dBm (the receiver reads zeros)", (double)ST.smeter_dbm);
    ui_scan_cmd(UI_SCAN_LISTEN, 6900000, 7400000);
    run(600);
    CHECK(D.lo == 7088000, "LISTEN: the RSP2 back at the receiver's LO, %lu Hz", (unsigned long)D.lo);
    ui_mon_cmd(UI_MON_OFF); run(20);
    sim_rsp_close(s_r);
}

int main(void)
{
    part1();
    part1_threads();
    part2();
    if (fails) { printf("sim_rsp: %d FAILED\n", fails); return 1; }
    printf("sim_rsp: all passed\n");
    return 0;
}
