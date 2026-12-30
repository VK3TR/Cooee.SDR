/* sim_mon.c: the simulator's signal monitor and scan (see sim_mon.h). The functions keep their
 * names from app/main.c, so a change to one can be carried to the other. */
#include "sim_mon.h"
#include "sim_rx.h"
#include "sim_radio.h"
#include "sigmon.h"
#include "spec_fft.h"
#include "scan_time.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define SMETER_CAL_DB 32.0f                  /* app/main.c */
#define SCAN_STEP_HZ  SPEC_WIDE_STEP_HZ

static ui_status_t *s_stp;
static bool s_mon_rows;
static struct {
    uint8_t st, plan;                        /* UI_SCAN_*; the plan: steps on or between the step grid */
    uint32_t from, to;
    uint16_t next;                           /* the next step of the sweep */
    scan_time_t tm;                          /* the sweep time (app/scan_time.h) */
    uint32_t due;                            /* when the next step is due */
} s_scan;

void sim_mon_init(ui_status_t *st) { s_stp = st; }
bool sim_mon_rows(void) { return s_mon_rows; }
bool sim_mon_scanning(void) { return s_scan.st == UI_SCAN_RUN; }

/* ---- as app/main.c ---- */
uint32_t sim_mon_step_hz(uint32_t from, int plan, int k)        /* scan_step_hz(): step k's centre (its LO) */
{
    return from + (plan ? 0u : SCAN_STEP_HZ / 2u) + (uint32_t)k * SCAN_STEP_HZ;
}
int sim_mon_steps(uint32_t from, uint32_t to, int plan)          /* scan_steps(): the steps that reach into from..to */
{
    const int64_t lo = (int64_t)sim_mon_step_hz(from, plan, 0) - SCAN_STEP_HZ / 2;
    return (int)(((int64_t)to - lo + SCAN_STEP_HZ - 1) / SCAN_STEP_HZ);
}
static uint32_t scan_step_hz(int k) { return sim_mon_step_hz(s_scan.from, s_scan.plan, k); }
static int scan_steps(void) { return sim_mon_steps(s_scan.from, s_scan.to, s_scan.plan); }

/* scan_sync(): the screen's scan state and range -> the sweep */
static void scan_sync(void)
{
    uint32_t f0, f1;
    const int want = ui_scan(&f0, &f1);
    const bool range = f0 != s_scan.from || f1 != s_scan.to;
    if (want == s_scan.st && (want == UI_SCAN_OFF || !range)) return;
    if (range || s_scan.st == UI_SCAN_OFF) {                    /* a new scan: from the start */
        s_scan.from = f0; s_scan.to = f1; s_scan.plan = 0; s_scan.next = 0;
        scan_time_reset(&s_scan.tm); s_stp->scan_sweep_ms = 0;
    }
    s_scan.st = (uint8_t)want;
    if (want == UI_SCAN_RUN) {
        /* until a sweep is timed: 8 steps take ~130 ms on the radio */
        ui_mon_look(s_scan.tm.ms ? s_scan.tm.ms : (uint32_t)scan_steps() * 17u);
        s_scan.due = 0;
        printf("scan: %lu-%lu kHz, %d steps\n", (unsigned long)(f0 / 1000u), (unsigned long)(f1 / 1000u), scan_steps());
    } else scan_time_pause(&s_scan.tm);                         /* LISTEN or off: this sweep is not timed */
}

/* monitor_sync(): the monitor on takes its rows (the decoders stop: sim_dec_apply sees
 * sim_mon_rows()); off gives them back */
void sim_mon_sync(void)
{
    const bool want = ui_mon_on();
    if (want && !s_mon_rows) {
        s_mon_rows = true; sim_radio_set_monitor(true);
        void *p = malloc(SIGMON_CAP * sizeof(sigmon_ent_t));
        if (!p) printf("monitor: no heap for %u bytes\n", (unsigned)(SIGMON_CAP * sizeof(sigmon_ent_t)));
        ui_mon_attach(p, p ? SIGMON_CAP : 0);
    }
    scan_sync();
    if (!want && s_mon_rows) {
        free(ui_mon_attach(NULL, 0));
        s_mon_rows = false; sim_radio_set_monitor(false);
    }
}

/* scan_batch_start() + scan_columns() + scan_take(): the steps due, each one block at its own LO
 * to x1 columns in dBm, all but its own 120 kHz (and from..to, and below the dial's floor) blank */
void sim_mon_scan_work(const settings_t *s, uint32_t now_ms, double t_s)
{
    if (s_scan.st != UI_SCAN_RUN) return;
    if (!s_scan.due) s_scan.due = now_ms;
    static int16_t seg[2 * SPEC_FFT_N];
    static float c[SPEC_COLS];
    static int8_t pos[SPEC_COLS];
    const float hpc = spec_fft_hz_per_col(1);
    for (int b = 0; b < SPEC_WIDE_SEGS_MAX && (int32_t)(now_ms - s_scan.due) >= 0; ++b) {
        const int steps = scan_steps();
        if (s_scan.next >= steps) s_scan.next = 0;
        uint32_t lo = scan_step_hz(s_scan.next);
        if (lo < SET_LO_MIN_HZ) lo = SET_LO_MIN_HZ;
        if (!sim_rx_scan_iq(s, lo, t_s, seg)) break;            /* an RSP2 still retuning: this step later */
        spec_fft_dc_reject(!s->dc_show);
        spec_fft_columns(seg, 0, 0, 1, 0.0f, c);
        spec_fft_peak_pos(1, 0.0f, pos);                        /* the monitor: carriers to a few Hz */
        const float g = sim_rx_dbfs_per_dbm_at(s, lo);          /* the step's front-end gain + the S-meter calibration */
        for (int q = 0; q < SPEC_COLS; ++q) {
            const double f = (double)lo + ((double)q - SPEC_COLS / 2 + 0.5) * hpc;
            if (fabs(f - (double)lo) > SCAN_STEP_HZ / 2 || f < (double)s_scan.from || f > (double)s_scan.to ||
                f < (double)SET_FREQ_MIN_HZ) c[q] = SPEC_NO_DATA_DB;
            else c[q] -= g;                                     /* dBm, as spec_to_dbm */
        }
        ui_mon_frame(c, pos, SPEC_COLS, lo, hpc, lo, now_ms);
        s_scan.due += SIM_MON_STEP_MS;
        if (++s_scan.next >= steps) {                           /* the end of a sweep: the other plan */
            s_scan.next = 0; s_scan.plan ^= 1u;
            if (scan_time_sweep_end(&s_scan.tm, now_ms)) { s_stp->scan_sweep_ms = s_scan.tm.ms; ui_mon_look(s_scan.tm.ms); }
        }
    }
    if ((int32_t)(now_ms - s_scan.due) > 1000) s_scan.due = now_ms;   /* behind (a stall): do not catch up in a burst */
}
