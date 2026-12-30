/* sim_mon.h: DECODE > MONITOR and its SCAN in the simulator (portable, no SDL).
 *
 * As app/main.c monitor_sync(), scan_sync(), scan_batch_start(), scan_columns() and scan_take():
 * the monitor takes its rows from the heap while it is on (the decoders are off then), and a
 * scan sweeps FROM..TO in 120 kHz steps, each step's columns to the monitor, with no spectrum
 * and no audio. The step's I/Q comes from sim_rx_scan_iq(): the synthetic band at any
 * frequency, or a recording's or a KiwiSDR's own band only. A step takes 20 ms, about what a
 * step takes on the radio (1-30 MHz, 242 steps: 4.9-5.0 s; README). */
#ifndef SIM_MON_H
#define SIM_MON_H
#include <stdbool.h>
#include <stdint.h>
#include "settings.h"
#include "ui.h"

#define SIM_MON_STEP_MS 20u

/* st: the main loop's status (the sweep time goes to st->scan_sweep_ms) */
void sim_mon_init(ui_status_t *st);
/* the monitor holds its rows: the decoders are off and the spectrum shows the RF */
bool sim_mon_rows(void);
/* every pass of the main loop, after the UI: rows on or off, the scan's state and range */
void sim_mon_sync(void);
/* a sweep runs (not LISTEN): no spectrum, the receiver's audio off */
bool sim_mon_scanning(void);
/* every pass while sim_mon_scanning(): the steps that are due by now_ms (t_s: the radio's time
 * of day, for the synthetic band) */
void sim_mon_scan_work(const settings_t *s, uint32_t now_ms, double t_s);

/* the scan's plan, for the host test: step k's LO, and the steps that reach into from..to */
uint32_t sim_mon_step_hz(uint32_t from, int plan, int k);
int      sim_mon_steps(uint32_t from, uint32_t to, int plan);

#endif
